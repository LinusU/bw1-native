#!/usr/bin/env python3
"""Disassemble a function of the original BW1W120 binaries, annotated with symbol names.

  tools/disasm.py WinMain@16              # by (substring of) mangled or demangled name
  tools/disasm.py 0x007dee50              # by address
  tools/disasm.py --module LHAudio NAME   # a DLL's function
  tools/disasm.py --find GGame::Process   # list matching symbols only

Call/jump targets and absolute operands that hit a known symbol are annotated as `; -> name`.
"""
import argparse, bisect, os, re, subprocess, sys
from pathlib import Path

import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

ROOT = Path(__file__).resolve().parent.parent
DECOMP = ROOT / "external" / "bw1-decomp"
MODULE_FILES = {None: "runblack-decrypted.exe", "LHAudio": "LHaudiodllR.dll", "LHLog": "LHLogR.dll",
                "LHMultiplayer": "LHMultiplayerR.dll", "LHDialog": "LHDialogLib.dll"}
LINE = re.compile(r"^(\S+) = (\.[\w$]+):0x([0-9A-Fa-f]+); // type:(\w+)(?: size:0x([0-9A-Fa-f]+))?(.*)$")
UNDNAME = "/opt/homebrew/opt/llvm/bin/llvm-undname"


def load_symbols(version, module):
    cfg = DECOMP / "config" / version
    path = cfg / module / "symbols.txt" if module else cfg / "symbols.txt"
    syms = []
    for line in path.read_text().splitlines():
        m = LINE.match(line)
        if m:
            name, sect, addr, typ, size, _ = m.groups()
            syms.append((int(addr, 16), int(size or "0", 16), name, typ, sect))
    syms.sort()
    return syms


def demangle(names):
    if not os.path.exists(UNDNAME):
        return {n: n for n in names}
    out = subprocess.run([UNDNAME], input="\n".join(names), capture_output=True, text=True).stdout
    res, lines = {}, out.split("\n")
    # llvm-undname echoes each input line followed by its demangling and a blank line
    i = 0
    while i + 1 < len(lines):
        if lines[i] in names:
            res[lines[i]] = lines[i + 1] if not lines[i + 1].startswith("error") else lines[i]
            i += 3
        else:
            i += 1
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("what")
    ap.add_argument("--version", default="BW1W120")
    ap.add_argument("--module")
    ap.add_argument("--find", action="store_true")
    ap.add_argument("--bytes", type=lambda s: int(s, 0), help="override size")
    a = ap.parse_args()

    syms = load_symbols(a.version, a.module)
    addrs = [s[0] for s in syms]
    target = None
    if re.fullmatch(r"(0x)?[0-9a-fA-F]{6,8}", a.what):
        addr = int(a.what, 16)
        i = bisect.bisect_right(addrs, addr) - 1
        target = syms[i] if i >= 0 else (addr, 0, "?", "function", ".text")
        if target[0] != addr:
            target = (addr, 0, f"{target[2]}+{addr - target[0]:#x}", "function", ".text")
    else:
        hits = [s for s in syms if a.what in s[2]]
        if not hits:
            dm = demangle([s[2] for s in syms if s[2].startswith("?")])
            hits = [s for s in syms if a.what in dm.get(s[2], "")]
        if a.find or len(hits) != 1:
            dm = demangle([h[2] for h in hits[:200]])
            for h in hits[:200]:
                print(f"{h[0]:08x} {h[1]:#7x} {h[3]:8s} {h[2]}  {dm.get(h[2], '') if dm.get(h[2]) != h[2] else ''}")
            if not a.find:
                print(f"{len(hits)} matches; be more specific", file=sys.stderr)
            return
        target = hits[0]

    pe = pefile.PE(str(DECOMP / "orig" / a.version / MODULE_FILES[a.module]), fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    addr, size = target[0], a.bytes or target[1] or 0x100
    data = pe.get_data(addr - base, size)
    names = {s[0]: s[2] for s in syms}
    dm = demangle([target[2]] if target[2].startswith("?") else [])
    print(f"; {target[2]}\n; {dm.get(target[2], '')}\n; {addr:#010x} size {size:#x}")
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    want = set()
    for ins in md.disasm(data, addr):
        note = ""
        for v in re.findall(r"0x[0-9a-f]+", ins.op_str):
            v = int(v, 16)
            if v in names and not (addr <= v < addr + size):
                want.add(names[v])
                note = f"  ; -> {names[v]}"
        print(f"{ins.address:08x}  {ins.mnemonic:7s} {ins.op_str}{note}")
    if want:
        dm = demangle([w for w in want if w.startswith("?")])
        print("\n; referenced symbols:")
        for w in sorted(want):
            print(f";   {w}" + (f"  =  {dm[w]}" if dm.get(w, w) != w else ""))


main()
