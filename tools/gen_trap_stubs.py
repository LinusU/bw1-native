#!/usr/bin/env python3
"""Generate trap stubs for every symbol the native link leaves undefined.

Input: the output of `nm -u` on a probe link made with `-undefined dynamic_lookup`.
Output: an assembly file defining each missing symbol:

- functions branch to bw1_trap_missing_function() with a description naming the symbol and, when
  it can be matched by name, its address in the original binary (so it can be disassembled with
  tools/disasm.py and implemented);
- data symbols get page-aligned storage that compat/src/trap.cpp protects at startup, so the first
  access faults with a diagnostic naming the symbol (BW1_MISSING_DATA=zero leaves them readable
  and zero-filled instead).

A report (missing.txt) lists everything, for triage.
"""
import argparse
import json, os, re, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DECOMP = ROOT / "external" / "bw1-decomp"
UNDNAME = "/opt/homebrew/opt/llvm/bin/llvm-undname"
LINE = re.compile(r"^(\S+) = (\.[\w$]+):0x([0-9A-Fa-f]+); // type:(\w+)(?: size:0x([0-9A-Fa-f]+))?")
PAGE = 16384

# Symbols the platform provides lazily or that must stay undefined for the dynamic linker.
SYSTEM_PREFIXES = ("_bw1_missing_data_", "_SDL_", "dyld_stub_binder", "___", "_OBJC_", "__Unwind", "_objc_")


def run(cmd, text):
    # llvm-undname exits non-zero when any name fails to demangle; its output is still line-aligned.
    return subprocess.run(cmd, input=text, capture_output=True, text=True).stdout


def itanium_demangle(names):
    out = run(["c++filt", "-_"], "\n".join(names)).split("\n")
    return dict(zip(names, out))


def msvc_demangle(names):
    if not os.path.exists(UNDNAME):
        return {}
    lines = run([UNDNAME], "\n".join(names)).split("\n")
    res, i = {}, 0
    names_set = set(names)
    while i + 1 < len(lines):
        if lines[i] in names_set:
            res[lines[i]] = lines[i + 1]
            i += 3
        else:
            i += 1
    return res


def key_of(demangled):
    """Reduce a demangled C++ name to `Qualified::name(params)` with normalised spelling."""
    s = demangled
    s = re.sub(r"\b(public|private|protected|static|virtual|class|struct|enum|union|const|__ptr64|"
               r"__cdecl|__stdcall|__thiscall|__fastcall)\b:?", "", s)
    s = s.replace(" ", "")
    s = s.replace("unsignedlong", "ulong").replace("unsignedint", "uint")
    s = s.replace("(void)", "()")
    m = re.search(r"([\w:~<>,`'\-\[\]\*&=!+/%^|]+)\((.*)\)", s)
    if not m:
        return s.split("::")[-2:] and s  # data: keep everything
    name, params = m.groups()
    # drop return type glued in front (`intFoo::Bar`) is impossible to split reliably; keep the
    # qualified name's last two components
    name = "::".join(name.split("::")[-2:]) if "::" in name else name
    return f"{name}({params})"


def name_key(demangled):
    s = re.sub(r"\(.*", "", demangled)
    s = s.split(" ")[-1]
    return "::".join(s.split("::")[-2:])


def load_original(version):
    cfg = DECOMP / "config" / version
    entries = []
    for path, module in [(cfg / "symbols.txt", None)] + [(p, p.parent.name) for p in sorted(cfg.glob("*/symbols.txt"))]:
        for line in path.read_text().splitlines():
            m = LINE.match(line)
            if m:
                name, _sect, addr, typ, size = m.groups()
                entries.append((name, int(addr, 16), int(size or "0", 16), typ, module))
    return entries


def build_index(version, cache):
    if cache.exists() and cache.stat().st_mtime >= (DECOMP / "config" / version / "symbols.txt").stat().st_mtime:
        return json.loads(cache.read_text())
    entries = load_original(version)
    mangled = [e[0] for e in entries if e[0].startswith("?")]
    dm = msvc_demangle(mangled)
    full, short = {}, {}
    for name, addr, size, typ, module in entries:
        if name.startswith("?"):
            d = dm.get(name, name)
        elif name.startswith("_") and "@" in name:
            d = name[1:].split("@")[0]  # _Func@12 (stdcall C)
        else:
            d = name.lstrip("_")
        rec = [name, addr, size, typ, module, d]
        full.setdefault(key_of(d), []).append(rec)
        short.setdefault(name_key(d), []).append(rec)
    idx = {"full": full, "short": short}
    cache.write_text(json.dumps(idx))
    return idx


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("probe", help="probe executable linked with -undefined dynamic_lookup")
    ap.add_argument("--version", default="BW1W120")
    ap.add_argument("--out-dir", required=True)
    a = ap.parse_args()
    out = Path(a.out_dir)
    out.mkdir(parents=True, exist_ok=True)

    undefined = subprocess.run(["nm", "-u", a.probe], check=True, capture_output=True, text=True).stdout
    (out / "undefined.txt").write_text(undefined)
    syms = sorted({l.strip() for l in undefined.splitlines() if l.strip()})
    syms = [s for s in syms if not s.startswith(SYSTEM_PREFIXES)]
    idx = build_index(a.version, out / "symbol-index.json")
    dm = itanium_demangle(syms)

    funcs, datas = [], []
    for s in syms:
        d = dm.get(s, s)
        is_data = s.startswith(("__ZTV", "__ZTI", "__ZTS", "__ZGV")) or (s.startswith("__Z") and "(" not in d)
        orig = idx["full"].get(key_of(d)) or idx["short"].get(name_key(d)) or []
        orig = orig[0] if len(orig) == 1 else (orig[0] if orig and all(o[1] == orig[0][1] for o in orig) else None)
        where = ""
        if orig:
            mod = f" ({orig[4]})" if orig[4] else ""
            where = f" [{a.version} {orig[1]:08x}{mod} {orig[0]}]"
        (datas if is_data else funcs).append((s, d, where, orig))

    asm = [
        "// Generated by tools/gen_trap_stubs.py. Do not edit.",
        "#if !defined(__aarch64__) || !defined(__APPLE__)",
        "#error trap stubs are only generated for arm64 macOS so far",
        "#endif",
        "\t.text",
    ]
    for i, (s, d, where, _o) in enumerate(funcs):
        asm += [f"\t.globl {s}", "\t.p2align 2", f"{s}:",
                f"\tadrp x0, Lf{i}@PAGE", f"\tadd x0, x0, Lf{i}@PAGEOFF", "\tb _bw1_trap_missing_function"]
    asm.append("\t.section __TEXT,__cstring,cstring_literals")
    for i, (s, d, where, _o) in enumerate(funcs):
        asm.append(f'Lf{i}: .asciz "{(d + where).replace(chr(92), chr(92) * 2).replace(chr(34), chr(92) + chr(34))}"')

    asm += ["\t.section __DATA,__bw1_missing", f"\t.p2align {PAGE.bit_length() - 1}", "\t.globl _bw1_missing_data_begin",
            "_bw1_missing_data_begin:"]
    for i, (s, d, where, orig) in enumerate(datas):
        size = max(PAGE, ((orig[2] * 2 if orig else 0) + PAGE - 1) // PAGE * PAGE)
        asm += [f"\t.globl {s}", f"\t.p2align {PAGE.bit_length() - 1}", f"{s}:", f"\t.space {size}"]
    asm += ["\t.globl _bw1_missing_data_end", "_bw1_missing_data_end:", "\t.space 8"]
    asm += ["\t.section __DATA,__const", "\t.p2align 3", "\t.globl _bw1_missing_data_table", "_bw1_missing_data_table:"]
    for i, (s, d, where, orig) in enumerate(datas):
        asm += [f"\t.quad {s}", f"\t.quad Ld{i}"]
    asm += ["\t.quad 0", "\t.quad 0", "\t.section __TEXT,__cstring,cstring_literals"]
    for i, (s, d, where, _o) in enumerate(datas):
        asm.append(f'Ld{i}: .asciz "{(d + where).replace(chr(92), chr(92) * 2).replace(chr(34), chr(92) + chr(34))}"')
    (out / "trap_stubs.S").write_text("\n".join(asm) + "\n")

    with open(out / "missing.txt", "w") as f:
        f.write(f"# {len(funcs)} missing functions, {len(datas)} missing data symbols\n")
        for kind, lst in (("F", funcs), ("D", datas)):
            for s, d, where, _o in lst:
                f.write(f"{kind} {d}{where}\n")
    matched = sum(1 for x in funcs + datas if x[3])
    print(f"trap stubs: {len(funcs)} functions, {len(datas)} data ({matched} matched to {a.version} addresses)",
          file=sys.stderr)


main()
