#!/usr/bin/env python3
"""Summarise a `ninja -k 0` log: failing units, first error per unit, and error categories.

Usage: tools/census.py build.log [--units] [--top N] [--grep TEXT]
"""
import argparse, collections, re, sys

ap = argparse.ArgumentParser()
ap.add_argument("log")
ap.add_argument("--top", type=int, default=40)
ap.add_argument("--units", action="store_true", help="list failing units with their first error")
ap.add_argument("--grep", help="only errors containing this text; prints file:line for each")
a = ap.parse_args()

err_re = re.compile(r"^(.*?):(\d+):(\d+): (?:fatal )?error: (.*)$")
failed_re = re.compile(r"^FAILED: .*?(\S+\.o)\s*$")
first = {}
cats = collections.Counter()
examples = {}
unit = None
total = 0
for line in open(a.log, errors="replace"):
    line = line.rstrip("\n")
    m = failed_re.match(line)
    if m:
        unit = m.group(1)
        continue
    m = err_re.match(line)
    if not m:
        continue
    total += 1
    path, ln, _, msg = m.groups()
    if a.grep and a.grep in msg:
        print(f"{path}:{ln}: {msg}")
    first.setdefault(unit, f"{path}:{ln}: {msg}")
    key = re.sub(r"'[^']*'", "'X'", msg)
    key = re.sub(r"\d+", "N", key)
    cats[key] += 1
    examples.setdefault(key, collections.Counter())[re.findall(r"'([^']*)'", msg)[0] if "'" in msg else ""] += 1

if a.grep:
    sys.exit()
print(f"{len(first)} failing units, {total} errors")
for key, n in cats.most_common(a.top):
    ex = ", ".join(f"{k}({v})" for k, v in examples[key].most_common(6))
    print(f"{n:6d}  {key}\n        {ex}")
if a.units:
    for u, e in sorted(first.items()):
        print(f"{u}\n    {e}")
