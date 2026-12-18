#!/usr/bin/env python3
"""Turn dump_units.py JSON into a CMake fragment listing sources per library.

Units matching a pattern (unit name or source path, fnmatch syntax) in native/skip-units.txt are left out (with the reason in that file).
"""
import fnmatch, json, sys
from pathlib import Path

units_json, skip_file, out = sys.argv[1:4]
units = json.loads(Path(units_json).read_text())
skip = {}
for line in Path(skip_file).read_text().splitlines():
    line = line.split("#", 1)[0].strip()
    if line:
        skip[line] = True

# Defines carrying the original Windows source paths only feed __FILE__-like strings; natively
# they are set globally to "" instead of escaped per unit.
DROP = ("SOURCE_DIRECTORY", "RELEASED_HEADERS_DIRECTORY", "BUILD_VERSION", "VERSION_", "NDEBUG", "_DEBUG")

def cm(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

libs = {}
lines = []
for u in units:
    if any(fnmatch.fnmatchcase(u["name"], p) or fnmatch.fnmatchcase(u["source"], p) for p in skip):
        continue
    libs.setdefault(u["lib"], []).append(u)
owners = {}
for lib, us in libs.items():
    for u in us:
        owners.setdefault(u["source"], set()).add(lib)
for lib, us in libs.items():
    lines.append(f"set(BW1_UNITS_{lib}")
    lines += [f"  ${{BW1_DECOMP_DIR}}/{u['source']}" for u in us]
    lines.append(")")
    for u in us:
        defs = [d for d in u["defines"] if not d.startswith(DROP)]
        src = f"${{BW1_DECOMP_DIR}}/{cm(u['source'])[1:-1]}"
        if len(owners[u["source"]]) > 1:
            # Source properties apply in every target compiling the source: keep each library's defines its own.
            defs = [f"$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,bw1_{lib}>:{d}>" for d in defs]
        if defs:
            lines.append(f"set_property(SOURCE {src} APPEND PROPERTY COMPILE_DEFINITIONS {cm(';'.join(defs))})")
        if u.get("includes"):
            lines.append(f"set_source_files_properties({src} PROPERTIES INCLUDE_DIRECTORIES {cm(';'.join(u['includes']))})")
        if u.get("forced_include"):
            lines.append(f"set_source_files_properties({src} PROPERTIES COMPILE_OPTIONS {cm('-include;' + u['forced_include'])})")
lines.append("set(BW1_UNIT_LIBS " + " ".join(libs) + ")")
Path(out).write_text("\n".join(lines) + "\n")
