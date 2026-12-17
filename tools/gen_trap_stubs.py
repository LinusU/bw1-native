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
# The checkout CMake builds (BW1_DECOMP_DIR), for its symbols.txt and original executable.
DECOMP = Path(os.environ.get("BW1_DECOMP_DIR", ROOT / "external" / "bw1-decomp"))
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
    s = s.split(" ")[-1].lstrip("*&")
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


# MSVC storage type codes of scalar variables (`?Name@Class@@2HA`, `?Name@@3MA`) and their native size.
# `long` is 64-bit natively, so J/K widen.
SCALAR_TYPES = {"C": (1, True), "D": (1, True), "E": (1, False), "_N": (1, False), "F": (2, True), "G": (2, False),
                "H": (4, True), "I": (4, False), "M": (4, None), "J": (8, True), "K": (8, False), "N": (8, None)}


class OriginalImage:
    def __init__(self, path):
        import pefile
        self.pe = pefile.PE(str(path), fast_load=True)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase

    def scalar(self, orig):
        name, addr = orig[0], orig[1]
        m = re.match(r"\?[^@]+@(?:[^@]+@)*@[23](_N|W4[^@]+@@|[C-N]|P.*)A$", name)
        if not m:
            return None
        code = "H" if m.group(1).startswith("W4") else m.group(1)
        if code.startswith("P"):
            # A pointer can only be carried over when it starts out null. MSVC also mangles arrays
            # of class objects (`GFieldInfo Infos[2]`) as pointers; those are not 4 bytes and must
            # stay full-size trap regions rather than become a single 8-byte pointer.
            if orig[2] != 4:
                return None
            raw = self.read(addr, 4)
            return bytes(8) if raw == bytes(4) else None
        size, signed = SCALAR_TYPES[code]
        width = {1: 1, 2: 2, 4: 4, 8: 4}[size] if code not in ("N",) else 8
        raw = self.read(addr, width)
        if raw is None:
            return None
        if size == 8 and width == 4:
            raw = int.from_bytes(raw, "little", signed=bool(signed)).to_bytes(8, "little", signed=bool(signed))
        return raw

    def read(self, addr, width):
        rva = addr - self.base
        sect = next((x for x in self.pe.sections if x.VirtualAddress <= rva < x.VirtualAddress + x.Misc_VirtualSize), None)
        if sect is None:
            return None
        off = rva - sect.VirtualAddress
        raw = sect.get_data()[off:off + width] if off + width <= sect.SizeOfRawData else b""
        return raw.ljust(width, b"\0")  # .bss tail


def lookup_orig(idx, d):
    """The original-binary symbol record for a demangled name, or None when absent or ambiguous."""
    orig = idx["full"].get(key_of(d)) or idx["short"].get(name_key(d)) or []
    return orig[0] if len(orig) == 1 else (orig[0] if orig and all(o[1] == orig[0][1] for o in orig) else None)


def where_of(orig, version):
    if not orig:
        return ""
    mod = f" ({orig[4]})" if orig[4] else ""
    return f" [{version} {orig[1]:08x}{mod} {orig[0]}]"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("probe", help="probe executable linked with -undefined dynamic_lookup")
    ap.add_argument("--version", default="BW1W120")
    ap.add_argument("--out-dir", required=True)
    a = ap.parse_args()
    out = Path(a.out_dir)
    out.mkdir(parents=True, exist_ok=True)

    # Only symbols no library provides; the rest are ordinary dylib imports.
    undefined = subprocess.run(["nm", "-m", "-u", a.probe], check=True, capture_output=True, text=True).stdout
    (out / "undefined.txt").write_text(undefined)
    syms = sorted({l.split()[-4] for l in undefined.splitlines() if l.endswith("(dynamically looked up)")})
    syms = [s for s in syms if not s.startswith(SYSTEM_PREFIXES)]
    idx = build_index(a.version, out / "symbol-index.json")
    dm = itanium_demangle(syms)

    funcs, datas = [], []
    for s in syms:
        d = dm.get(s, s) if s.startswith("__Z") else s[1:]
        is_data = s.startswith(("__ZTV", "__ZTI", "__ZTS", "__ZGV")) or (s.startswith("__Z") and "(" not in d)
        orig = lookup_orig(idx, d)
        # Itanium does not mangle namespace-scope variables, so an unmangled name may be data too.
        if orig and orig[3] == "object":
            is_data = True
        where = where_of(orig, a.version)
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

    # RTTI of a class whose key function is missing: a type_info without base classes still gives
    # typeid() identity and a name. The class cannot be instantiated anyway (its vtable traps).
    rtti = [x for x in datas if x[0].startswith("__ZTI")]
    datas = [x for x in datas if not x[0].startswith("__ZTI")]
    asm += ["\t.section __DATA,__const"]
    for i, (s, d, where, orig) in enumerate(rtti):
        mangled = s[len("__ZTI"):]
        asm += [f"\t.globl {s}", "\t.p2align 3", f"{s}:",
                "\t.quad __ZTVN10__cxxabiv117__class_type_infoE+16", f"\t.quad Lrtti_name{i}"]
    asm.append("\t.section __TEXT,__const")
    for i, (s, d, where, orig) in enumerate(rtti):
        asm.append(f'Lrtti_name{i}: .asciz "{s[len("__ZTI"):]}"')

    # Scalar globals whose defining unit is not compiled yet get their original initial value, so the
    # game runs on; everything else stays unmapped and traps on first access.
    image = OriginalImage(DECOMP / "orig" / a.version / "runblack-decrypted.exe")
    scalars = [(s, d, where, orig, image.scalar(orig)) for s, d, where, orig in datas if orig and orig[4] is None]
    scalars = [x for x in scalars if x[4] is not None]
    datas = [x for x in datas if x[0] not in {y[0] for y in scalars}]
    asm += ["\t.section __DATA,__data"]
    for s, d, where, orig, value in scalars:
        asm += [f"\t.globl {s}", "\t.p2align 3", f"{s}:", "\t.byte " + ", ".join(str(b) for b in value)]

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
        f.write(f"# {len(funcs)} missing functions, {len(datas)} missing data symbols, "
                f"{len(scalars)} scalars initialised from {a.version}, {len(rtti)} type_infos synthesised\n")
        for kind, lst in (("F", funcs), ("D", datas), ("S", [x[:4] for x in scalars])):
            for s, d, where, _o in lst:
                f.write(f"{kind} {d}{where}\n")
    matched = sum(1 for x in funcs + datas + scalars if x[3])
    print(f"trap stubs: {len(funcs)} functions, {len(datas)} data ({matched} matched to {a.version} addresses)",
          file=sys.stderr)


if __name__ == "__main__":
    main()
