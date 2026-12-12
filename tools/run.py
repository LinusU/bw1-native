#!/usr/bin/env python3
"""Run the native game once and report what happened, for the build-run-diagnose loop.

  tools/run.py [--build build] [--timeout 30] [--game-dir DIR] [-- game args]

Outcome is one of: EXIT (clean exit), MISSING FUNCTION / MISSING DATA / UNIMPLEMENTED / CRASH /
ABORT (from compat/src/trap.cpp), HANG (still running at the timeout; all threads are sampled with
lldb before it is killed). Backtraces are symbolicated with atos. The full log is written to
<build>/runs/last.log; `--json` prints a machine-readable summary.
"""
import argparse, json, os, re, signal, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

ap = argparse.ArgumentParser()
ap.add_argument("--build", default=str(ROOT / "build"))
ap.add_argument("--timeout", type=float, default=30)
ap.add_argument("--game-dir", default=os.environ.get("BW1_GAME_DIR", os.path.expanduser("~/Games/black-and-white-142")))
ap.add_argument("--json", action="store_true")
ap.add_argument("--env", action="append", default=[], help="extra KEY=VALUE for the game")
ap.add_argument("args", nargs="*")
a = ap.parse_args()

build = Path(a.build)
exe = build / "blackandwhite"
runs = build / "runs"
runs.mkdir(exist_ok=True)
crash_log = runs / "crash.log"
crash_log.unlink(missing_ok=True)
log_path = runs / "last.log"

env = dict(os.environ, BW1_GAME_DIR=a.game_dir, BW1_CRASH_LOG=str(crash_log))
for kv in a.env:
    k, _, v = kv.partition("=")
    env[k] = v

start = time.time()
with open(log_path, "w") as log:
    proc = subprocess.Popen([str(exe), *a.args], stdout=log, stderr=subprocess.STDOUT, env=env,
                            cwd=a.game_dir)  # static initializers run before main() can chdir
    try:
        code = proc.wait(timeout=a.timeout)
        outcome = None
    except subprocess.TimeoutExpired:
        outcome = "HANG"
        sample = subprocess.run(
            ["lldb", "--batch", "-p", str(proc.pid), "-o", "thread backtrace all", "-o", "detach"],
            capture_output=True, text=True, timeout=120).stdout
        log.write("\n=== BW1 HANG: still running after %.0fs; thread backtraces:\n%s\n=== end\n" % (a.timeout, sample))
        proc.kill()
        code = proc.wait()

text = log_path.read_text(errors="replace")
m = re.search(r"=== BW1 ([A-Z ]+): (.*)", text)
if outcome is None:
    outcome = m.group(1) if m else ("EXIT" if code == 0 else f"EXIT {code}")
detail = m.group(2) if m else ""

# Symbolicate "0x... " frames from backtrace_symbols_fd output.
frames = re.findall(r"^\d+\s+(\S+)\s+(0x[0-9a-f]+)\s+(.*)$", text, re.M)
symbolicated = []
addrs = [f[1] for f in frames if f[0].startswith("blackandwhite")]
if addrs:
    # The process ran with ASLR, so atos needs the load address. Recover the slide from a frame whose
    # "symbol + offset" names a symbol the executable defines.
    nm = subprocess.run(["nm", "-U", str(exe)], capture_output=True, text=True).stdout
    sym_addrs = {}
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) == 3:
            sym_addrs.setdefault(parts[2], int(parts[0], 16))
    load = 0x100000000
    for module, addr, rest in frames:
        m2 = re.match(r"(\S+) \+ (\d+)$", rest.strip())
        if module.startswith("blackandwhite") and m2:
            sym = "_" + m2.group(1)
            if sym in sym_addrs:
                load += int(addr, 16) - int(m2.group(2)) - sym_addrs[sym]
                break
    out = subprocess.run(["atos", "-o", str(exe), "-arch", "arm64", "-l", hex(load), *addrs],
                         capture_output=True, text=True).stdout
    symbolicated = out.strip().splitlines()

summary = {"outcome": outcome, "detail": detail, "exit_code": code, "seconds": round(time.time() - start, 1),
           "log": str(log_path), "backtrace": symbolicated}
if a.json:
    print(json.dumps(summary, indent=1))
else:
    print(f"{outcome}: {detail}  ({summary['seconds']}s, exit {code})")
    for line in symbolicated[:40]:
        print("   ", line)
    print(f"log: {log_path}")
