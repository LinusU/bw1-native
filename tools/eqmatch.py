#!/usr/bin/env python3
# usage: tools/eqmatch.py DECOMP_DIR [STATUS]
# Lists the objdiff match of every unit configure.py gives STATUS (default Equivalent), best first,
# from DECOMP_DIR/build/BW1W120/report.json: candidates for Matching and upstreaming.
import json, re, sys
d = sys.argv[1]; status = sys.argv[2] if len(sys.argv) > 2 else "Equivalent"
units = set(re.findall(r'Object\(\s*' + status + r',\s*"([^"]+)"', open(d + "/configure.py").read()))
rows = []
for u in json.load(open(d + "/build/BW1W120/report.json"))["units"]:
    name = u["name"].split("/", 1)[1]
    if name.rsplit(".", 1)[0] not in {x.rsplit(".", 1)[0] for x in units}: continue
    m = u["measures"]
    code = int(m.get("total_code", 0)); mc = int(m.get("matched_code", 0))
    fns = int(m.get("total_functions", 0)); mf = int(m.get("matched_functions", 0))
    data = int(m.get("total_data", 0)); md = int(m.get("matched_data", 0))
    rows.append((m.get("fuzzy_match_percent", 0), name, fns - mf, code - mc, fns, code, data - md))
rows.sort(key=lambda r: (-r[0], r[3], r[6]))
print(f"{'fuzzy%':>7} {'fn left':>7} {'code left':>9} {'data left':>9} {'fns':>5}  unit")
for f, n, fl, bl, fns, code, dl in rows: print(f"{f:7.2f} {fl:7} {bl:9} {dl:9} {fns:5}  {n}")
print(len(rows), "units")
