#!/usr/bin/env python3
"""Dump the translation units upstream configure.py builds for a version, as JSON.

Runs the decomp's configure.py with its build generation replaced, so the unit list
(and per-unit defines) always follow upstream without us duplicating it.
"""
import argparse, json, os, runpy, sys
from pathlib import Path

ap = argparse.ArgumentParser()
ap.add_argument("--decomp", required=True)
ap.add_argument("--version", default="BW1W120")
ap.add_argument("-o", "--output", required=True)
a = ap.parse_args()

decomp = Path(a.decomp).resolve()
os.chdir(decomp)
sys.path.insert(0, str(decomp))
import tools.project as project  # noqa: E402

captured = {}
project.generate_build = lambda config: captured.setdefault("config", config)
sys.argv = ["configure.py", "--version", a.version]
runpy.run_path(str(decomp / "configure.py"), run_name="__main__")
config = captured["config"]

units = []
for lib in config.libs:
    for obj in lib["objects"]:
        o = obj.options
        if o.get("lib_archive"):
            continue  # objects taken from prebuilt static libraries (libcmt etc.)
        src_dir = Path(o.get("src_dir") or config.src_dir)
        source = src_dir / (o.get("source") or obj.name)
        if source.suffix not in (".c", ".cpp"):
            continue
        flags = list(o.get("cflags") or lib.get("cflags") or []) + list(o.get("extra_cflags") or [])
        defines = [f[2:] for f in flags if f.startswith(("/D", "-D"))]
        # /I takes its directory as the next flag. MSVC-only directories (compiler, SDK, our
        # include/ shims) are replaced natively by compat/include.
        includes = []
        for i, f in enumerate(flags):
            d = flags[i + 1] if f == "/I" and i + 1 < len(flags) else (f[2:] if f.startswith("/I") and len(f) > 2 else None)
            # `src` itself is on the target's include path already, after compat/include.
            if d and d != "src" and not d.startswith(("build/", "orig/", "include")) and (decomp / d).is_dir():
                includes.append(str((decomp / d).resolve()))
        pch = o.get("pch")
        forced = None
        if pch and pch.get("forced", True):
            forced = str((decomp / Path(pch["source"]).parent / pch["header"]).resolve())
        units.append({
            "lib": lib["lib"],
            "name": obj.name,
            "source": str(source),
            "status": "Matching" if obj.completed else "NonMatching",
            "defines": defines,
            "includes": includes,
            "forced_include": forced,
        })

Path(a.output).write_text(json.dumps(units, indent=1))
print(f"{len(units)} units", file=sys.stderr)
