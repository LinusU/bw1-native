#!/usr/bin/env python3
"""Generate a translation unit that makes the C++ compiler emit the vtables of classes whose key
function is missing.

Itanium emits a class's vtable (and its type_info) only in the unit that defines its key function,
the first non-inline, non-pure virtual function declared in the class. While that unit is not
decompiled yet, no vtable exists, and constructing the class faults on an unmapped vtable pointer.

Input: the stage-1 probe (linked without the output of this script), whose `nm -u` lists the
`__ZTV<class>` symbols nobody defines. For each such class this script finds its header, asks clang
for the class's key function, and writes a unit that includes the header and defines the key function
with a body that calls bw1_trap_missing_function() with the same description the asm stubs use.
Compiling that unit emits the vtable (every virtual slot filled, unimplemented ones resolving to the
asm trap stubs), the typeinfo and the VTT. Once the real key function is decompiled, the class stops
being listed and drops out of the generated unit by itself.

The unit is compiled with the flags CMake gives it (read from compile_commands.json).
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_trap_stubs as g  # noqa: E402

CLANGXX = "/opt/homebrew/opt/llvm/bin/clang++"
DEF_RE = re.compile(r"\b(?:class|struct)\s+(?:__declspec\s*\([^)]*\)\s*)?(\w+)\s*(?::[^;{]*)?\{")


def compile_flags(compile_commands, source):
    for e in json.loads(Path(compile_commands).read_text()):
        if e["file"] == source:
            argv = shlex.split(e["command"])
            flags, i = [], 1
            while i < len(argv):
                if argv[i] in ("-o", "-c"):
                    i += 2
                    continue
                if argv[i] == source:
                    i += 1
                    continue
                flags.append(argv[i])
                i += 1
            return flags
    sys.exit(f"gen_vtable_keys: {source} is not in {compile_commands}")


def header_index(src):
    """class name -> [header paths relative to src] for every class defined in a header."""
    idx, h = {}, hashlib.sha1()
    for path in sorted(src.rglob("*.h")):
        st = path.stat()
        h.update(f"{path}:{st.st_mtime_ns}:{st.st_size}\n".encode())
        text = path.read_text(errors="replace")
        for m in DEF_RE.finditer(text):
            idx.setdefault(m.group(1), []).append(str(path.relative_to(src)))
    return idx, h.hexdigest()


def pick_header(name, cands):
    if not cands:
        return None
    base = name.split("::")[0]
    for c in cands:
        if Path(c).stem == base:
            return c
    return sorted(cands)[0]


def split_signature(qual):
    """`R (P, Q) const` -> (R, `P, Q`, ` const`), or None for return types with parentheses."""
    qual = re.sub(r"__attribute__\(\(.*?\)\)\s*", "", qual).strip()
    depth, start = 0, None
    for i, ch in enumerate(qual):
        if ch == "(":
            if depth == 0 and start is None:
                start = i
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0 and start is not None:
                return qual[:start].strip(), qual[start + 1:i], qual[i + 1:]
    return None


def first_json_objects(text):
    dec, i = json.JSONDecoder(), 0
    while i < len(text):
        while i < len(text) and text[i].isspace():
            i += 1
        if i >= len(text):
            break
        obj, i = dec.raw_decode(text, i)
        yield obj


# Some headers rely on declarations their usual includer has already seen; these headers go first
# when a header does not compile on its own.
PRELUDE_HEADERS = ["Black/GameOSFile.h", "Black/PSysModifiers.h"]


def key_function(flags, src, scratch, cls, header):
    """Return ('key', method json) / ('nokey', None) / ('error', message) for one class."""
    tu = scratch / (cls.replace("::", "__") + ".cpp")
    for prelude in ([], PRELUDE_HEADERS):
        tu.write_text("".join(f'#include "{h}"\n' for h in prelude + [header]))
        r = subprocess.run([CLANGXX, *flags, "-fsyntax-only", "-Xclang", "-ast-dump=json", "-Xclang",
                            f"-ast-dump-filter={cls}", str(tu)], capture_output=True, text=True)
        if not re.search(r"\berror\b", r.stderr):
            break
    if re.search(r"\berror\b", r.stderr):
        first = next((l for l in r.stderr.splitlines() if "error" in l), "")
        return "error", f"header does not compile: {first.strip()[:200]}"
    last = cls.split("::")[-1]
    try:
        for o in first_json_objects(r.stdout):
            if o.get("kind") == "CXXRecordDecl" and o.get("name") == last and o.get("completeDefinition"):
                for m in o.get("inner", []):
                    if m.get("kind") not in ("CXXMethodDecl", "CXXDestructorDecl") or not m.get("virtual"):
                        continue
                    if m.get("pure") or m.get("inline") or any(x.get("kind") == "CompoundStmt" for x in m.get("inner", [])):
                        continue
                    if m.get("explicitlyDefaulted") or m.get("storageClass") == "static":
                        continue
                    return "key", m
                return "nokey", None
    except json.JSONDecodeError as e:
        return "error", f"unparsable AST dump: {e}"
    return "error", "class definition not found in the AST"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("probe", help="stage-1 probe executable (linked with -undefined dynamic_lookup)")
    ap.add_argument("--version", default="BW1W120")
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--source", required=True, help="path of the unit to write")
    ap.add_argument("--compile-commands", required=True)
    a = ap.parse_args()
    out = Path(a.out_dir)
    out.mkdir(parents=True, exist_ok=True)
    scratch = out / "vtable-scratch"
    scratch.mkdir(exist_ok=True)
    src = g.DECOMP / "src"

    undefined = subprocess.run(["nm", "-m", "-u", a.probe], check=True, capture_output=True, text=True).stdout
    syms = sorted({l.split()[-4] for l in undefined.splitlines() if l.endswith("(dynamically looked up)")})
    ztv = [s for s in syms if s.startswith("__ZTV")]
    dm = g.itanium_demangle(ztv)
    classes = sorted({dm[s].removeprefix("vtable for ") for s in ztv})

    flags = compile_flags(a.compile_commands, a.source)
    hdrs, hdr_hash = header_index(src)
    sig = hashlib.sha1((Path(__file__).read_text() + hdr_hash + "\0".join(flags) + "\0".join(classes)).encode()).hexdigest()
    cache = out / "vtable-keys.json"
    results = None
    if cache.exists():
        c = json.loads(cache.read_text())
        if c.get("sig") == sig:
            results = c["results"]
    if results is None:
        # A nested class lives in the header of its outermost class.
        chosen = {cls: pick_header(cls.split("::")[0], hdrs.get(cls.split("::")[0], [])) for cls in classes}

        def work(cls):
            if "<" in cls or "(" in cls:
                return cls, ("error", "template or anonymous class")
            if not chosen[cls]:
                return cls, ("error", "no header defines the class")
            return cls, key_function(flags, src, scratch, cls, chosen[cls]) + (chosen[cls],)

        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
            results = dict(ex.map(work, classes))
        results = {k: list(v) for k, v in results.items()}
        cache.write_text(json.dumps({"sig": sig, "results": results}, indent=1, sort_keys=True))

    idx = g.build_index(a.version, out / "symbol-index.json")
    entries, report = [], []  # entries: (cls, header, definition text)
    for cls in classes:
        kind, payload, *rest = results[cls]
        if kind != "key":
            report.append((cls, kind, payload or "no key function: the vtable is emitted where it is used"))
            continue
        header = rest[0]
        m = payload
        sigparts = split_signature(m["type"]["qualType"])
        if sigparts is None:
            report.append((cls, "error", f"unsupported signature {m['type']['qualType']}"))
            continue
        ret, params, quals = sigparts
        mangled = m["mangledName"]
        d = g.itanium_demangle([mangled])[mangled]
        desc = d + g.where_of(g.lookup_orig(idx, d), a.version)
        if m["kind"] == "CXXDestructorDecl":
            head = f"{cls}::~{cls.split('::')[-1]}({params}){quals}"
        else:
            head = f"auto {cls}::{m['name']}({params}){quals} -> {ret}"
        entries.append((cls, header, f"{head}\n{{\n\tbw1_trap_missing_function({json.dumps(desc)});\n}}\n"))
        report.append((cls, "key", f"{m['name']}  {mangled}"))

    def render(items):
        text = ["// Generated by tools/gen_vtable_keys.py. Do not edit.",
                "// Defines the missing key function of each class below so that the compiler emits its vtable,",
                "// typeinfo and VTT; calling the key function itself traps like any other missing function."]
        for h in PRELUDE_HEADERS + sorted({e[1] for e in items} - set(PRELUDE_HEADERS)):
            text.append(f'#include "{h}"')
        text.append('extern "C" [[noreturn]] void bw1_trap_missing_function(const char* description);')
        text.append("")
        text += [e[2] for e in items]
        return "\n".join(text) + "\n"

    source = Path(a.source)

    def check(items):
        probe_tu = scratch / "check.cpp"
        probe_tu.write_text(render(items))
        r = subprocess.run([CLANGXX, *flags, "-fsyntax-only", str(probe_tu)], capture_output=True, text=True)
        return r.returncode == 0, r.stderr

    ok, err = check(entries)
    if not ok:
        # Drop the classes that do not compile on their own; keep the rest.
        good = []
        for e in entries:
            if check([e])[0]:
                good.append(e)
            else:
                report.append((e[0], "error", "generated key function does not compile"))
        entries = good
        ok, err = check(entries)
        if not ok:
            sys.exit("gen_vtable_keys: the combined unit does not compile:\n" + err[:4000])
    # Leave the file untouched when nothing changed, so that ninja does not rebuild the object.
    final = render(entries)
    if not source.exists() or source.read_text() != final:
        source.write_text(final)

    done = {e[0] for e in entries}
    with open(out / "vtable-keys.txt", "w") as f:
        f.write(f"# {len(classes)} classes without vtable, {len(done)} given a trapping key function\n")
        for cls, kind, info in sorted(report):
            state = "OK" if cls in done else ("NOKEY" if kind == "nokey" else "SKIPPED")
            f.write(f"{state} {cls}: {info}\n")
    print(f"vtable keys: {len(done)} of {len(classes)} classes", file=sys.stderr)


main()
