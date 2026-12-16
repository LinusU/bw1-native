#!/usr/bin/env python3
"""Report which code a drydock run executed: our compiled source, or bytes lifted from the original.

  tools/coverage.py COVERAGE --exe EXE --report REPORT [--decomp DIR] [--out functions.tsv]

COVERAGE is the file `drydock run --coverage` writes (executed blocks: "address length" in hex),
EXE the executable that ran and REPORT that run's report.json (for the DLLs' load addresses).
The executable must keep the original layout, as the bw1-decomp `equivalent` branch links it:
an address in the original .text belongs to the unit splits.txt gives it, and runs that unit's
compiled code only if the unit is Matching; Equivalent units' compiled code is in eq* sections.

A function objdiff matches 100% (the decomp's build/BW1W120/report.json, from `ninja`) counts as
source in a NonMatching unit, whose original bytes the link uses: they are the same bytes. Not in an
Equivalent unit: objdiff reports 100% for functions such a unit's source does not define.

Original functions are counted per function (symbols.txt), and a function's whole size counts once
any of it runs. Those not matched are written to --out, by unit, the largest first: the worklist
for running on source alone.
"""
import argparse
import bisect
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERSION = "BW1W120"
UNIT_STATE = re.compile(r'Object\(\s*(Matching|NonMatching|Equivalent)\s*,\s*"([^"]+)"')
SPLIT_UNIT = re.compile(r"^(\S.*):\s*$")
SPLIT_TEXT = re.compile(r"^\s+\.text\s+start:0x([0-9A-Fa-f]+)\s+end:0x([0-9A-Fa-f]+)")
SYMBOL = re.compile(r"^(\S+) = \.text:0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)")


def unit_states(decomp: Path):
    return {name: state for state, name in UNIT_STATE.findall((decomp / "configure.py").read_text())}


def text_splits(decomp: Path):
    """Sorted (start, end, unit) ranges of the original .text."""
    out, unit = [], None
    for line in (decomp / "config" / VERSION / "splits.txt").read_text().splitlines():
        m = SPLIT_UNIT.match(line)
        if m:
            unit = m[1]
            continue
        m = SPLIT_TEXT.match(line)
        if m and unit:
            out.append((int(m[1], 16), int(m[2], 16), unit))
    return sorted(out)


def functions(decomp: Path):
    """Sorted (start, size, name) of the original .text's functions."""
    out = []
    for line in (decomp / "config" / VERSION / "symbols.txt").read_text().splitlines():
        m = SYMBOL.match(line)
        if m:
            out.append((int(m[2], 16), int(m[3], 16), m[1]))
    return sorted(out)


def matched_functions(report: Path):
    """Names of the functions objdiff matches 100%."""
    if not report.exists():
        sys.exit(f"{report} is missing: build it with ninja in the decomp")
    units = json.loads(report.read_text())["units"]
    return {f["name"] for u in units for f in u.get("functions", []) if f.get("fuzzy_match_percent") == 100.0}


def exe_sections(exe: Path):
    sys.path.insert(0, str(next((ROOT / ".venv" / "lib").glob("python*/site-packages"))))
    import pefile

    pe = pefile.PE(str(exe), fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    sections = [
        (base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize, s.Name.rstrip(b"\0").decode())
        for s in pe.sections
    ]
    return base, base + pe.OPTIONAL_HEADER.SizeOfImage, sections


def find(ranges, starts, address):
    i = bisect.bisect_right(starts, address) - 1
    return ranges[i] if i >= 0 and ranges[i][0] <= address < ranges[i][1] else None


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("coverage", type=Path)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--decomp", type=Path, default=ROOT / "work" / "equivalent")
    parser.add_argument("--out", type=Path, help="write the original functions executed here (TSV)")
    parser.add_argument("--objdiff-report", type=Path, help="default: DECOMP/build/BW1W120/report.json")
    args = parser.parse_args()

    states = unit_states(args.decomp)
    splits = text_splits(args.decomp)
    split_starts = [s[0] for s in splits]
    funcs = functions(args.decomp)
    matched = matched_functions(args.objdiff_report or args.decomp / "build" / VERSION / "report.json")
    func_starts = [f[0] for f in funcs]
    image_lo, image_hi, sections = exe_sections(args.exe)
    regions = sorted(
        (r["base"], r["tag"]) for r in json.loads(args.report.read_text()).get("code_pages_by_region", [])
    )
    region_bases = [r[0] for r in regions]

    blocks = [tuple(int(x, 16) for x in line.split()) for line in args.coverage.read_text().splitlines() if line]
    # Executed bytes by category, and executed original functions by unit.
    total = defaultdict(int)
    per_unit = defaultdict(dict)
    seen_funcs = set()
    for address, length in blocks:
        if not image_lo <= address < image_hi:
            i = bisect.bisect_right(region_bases, address) - 1
            total[f"DLL {regions[i][1] if i >= 0 else '?'}"] += length
            continue
        section = next((name for lo, hi, name in sections if lo <= address < hi), "?")
        if section.startswith("eq"):
            total["Equivalent units (source)"] += length
            continue
        split = find(splits, split_starts, address)
        unit = split[2] if split else None
        state = states.get(unit, "no source") if unit else "no unit"
        if state == "Matching":
            total["Matching units (source)"] += length
            continue
        i = bisect.bisect_right(func_starts, address) - 1
        start, size, name = funcs[i] if i >= 0 and funcs[i][0] <= address < funcs[i][0] + funcs[i][1] else (address, 0, f"?{address:08x}")
        # An Equivalent unit's compiled code is in eq* sections, so its original .text runs only for
        # functions the source lacks, whatever objdiff reports for them.
        if name in matched and state != "Equivalent":
            total[f"matched functions in {state} units (source)"] += length
            continue
        total[f"{state} units (original)"] += length
        if start not in seen_funcs:
            seen_funcs.add(start)
            per_unit[(state, unit or "?")][start] = (size, name)

    exe_total = sum(v for k, v in total.items() if not k.startswith("DLL"))
    print(f"executed blocks: {len(blocks)}, executable bytes: {exe_total}")
    for key, value in sorted(total.items(), key=lambda kv: (kv[0].startswith("DLL"), -kv[1])):
        share = f"{100 * value / exe_total:5.1f}%" if not key.startswith("DLL") else "      "
        print(f"  {key:48} {value:9} bytes {share}")

    units = sorted(per_unit.items(), key=lambda kv: -sum(s for s, _ in kv[1].values()))
    fn_total = sum(len(f) for _, f in units)
    size_total = sum(s for _, f in units for s, _ in f.values())
    print(f"\nunmatched original functions executed: {fn_total} ({size_total // 1024} KiB) in {len(units)} units; largest:")
    for (state, unit), fs in units[:25]:
        print(f"  {sum(s for s, _ in fs.values()):7} bytes {len(fs):4} functions  {state:11} {unit}")
    if args.out:
        with args.out.open("w") as f:
            f.write("state\tunit\taddress\tsize\tfunction\n")
            for (state, unit), fs in units:
                for start, (size, name) in sorted(fs.items()):
                    f.write(f"{state}\t{unit}\t0x{start:08x}\t{size}\t{name}\n")


if __name__ == "__main__":
    main()
