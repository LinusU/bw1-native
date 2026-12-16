#!/usr/bin/env python3
"""Play the x86 build from bw1-decomp under drydock and record where it crashed or hung.

  tools/drydock.py play [--no-build]     build, link with a map, play in a window
  tools/drydock.py play --exe EXE        play a given executable, such as the original, unsymbolized
  tools/drydock.py replay [RUN]           replay a run's recorded input headless
  tools/drydock.py symbolize [RUN]        print a run's crash report again

Each play run gets its own directory, local/runs/<time>/, holding the executable and linker map it
ran, the overlay it started from, its refresh rate if not the default (refresh-hz), drydock's
report.json and provenance.json (with the recorded input), and crash.txt: where each thread was,
and for a crash the faulting function, the recent API calls with their callers and the code
addresses on the stack, each named from the map. For a hang,
press Ctrl-C in the terminal: drydock stops the session and still writes its report.

A function name ending in `$orig$eq$...` is the original copy of a function an Equivalent unit
replaced (it should be unreachable); one in an `eq*` section is compiled code from an Equivalent unit.

Saves and settings persist in local/runs/overlay between runs; the game directory is mounted
read-only. RUN defaults to the latest run.
"""
import argparse
import bisect
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNS = ROOT / "local" / "runs"
OVERLAY = RUNS / "overlay"
DECOMP = ROOT / "work" / "equivalent"
VENV_BIN = ROOT / ".venv" / "bin"
DRYDOCK = Path(os.environ.get("DRYDOCK", Path.home() / "coding" / "drydock86" / "target" / "release" / "drydock"))
GAME_DIR = Path(os.environ.get("BW1_GAME_DIR", Path.home() / "Games" / "black-and-white-142"))
VERSION = "BW1W120"
EXE_TARGET = f"build/{VERSION}/runblack-linked.exe"
REPLAY_MARGIN_SECONDS = 5
RECENT_APIS = 12
STACK_CALLERS = 12
UNHANDLED_EXCEPTION_FILTER = "KERNEL32!UnhandledExceptionFilter"
MAP_LINE = re.compile(r"\s*([0-9a-f]{4}):[0-9a-f]+\s+(\S+)\s+([0-9a-f]{16})\s+(?:f\s+)?(?:i\s+)?(\S+)")
SECTION_LINE = re.compile(r"\s*([0-9a-f]{4}):([0-9a-f]{8})\s+([0-9a-f]{8})H\s+(\S+)\s+(CODE|DATA)")


def build(decomp: Path, run: Path) -> None:
    env = dict(os.environ, PATH=f"{VENV_BIN}:{os.environ['PATH']}")
    rsp = decomp / f"{EXE_TARGET}.rsp"
    if not rsp.exists():
        # The link's response file is kept only by a link run with keeprsp: force one.
        (decomp / EXE_TARGET).unlink(missing_ok=True)
    subprocess.run(["ninja", "-d", "keeprsp", EXE_TARGET], cwd=decomp, env=env, check=True)
    link = subprocess.run(
        ["ninja", "-t", "commands", EXE_TARGET], cwd=decomp, env=env, check=True, capture_output=True, text=True
    ).stdout.strip().splitlines()[-1]
    # Relink into the run directory with a map: ninja's link writes none.
    link = link.replace(f"/OUT:{EXE_TARGET}", f"/OUT:{run / 'runblack.exe'} /MAP:{run / 'runblack.map'}")
    subprocess.run(link, cwd=decomp, env=env, shell=True, check=True, stderr=subprocess.DEVNULL)


class LinkerMap:
    def __init__(self, path: Path) -> None:
        rows = []
        for line in (path.read_text(errors="replace") if path.exists() else "").splitlines():
            m = MAP_LINE.match(line)
            if m:
                rows.append((int(m[3], 16), m[2], m[4], int(m[1], 16)))
        rows.sort()
        self.rows = rows
        self.addresses = [r[0] for r in rows]

    def name(self, address: int) -> str:
        i = bisect.bisect_right(self.addresses, address) - 1
        if i < 0:
            return "?"
        start, name, obj, _ = self.rows[i]
        return f"{name}+0x{address - start:x} ({obj})"


def code_ranges(exe: Path):
    sys.path.insert(0, str(next((ROOT / ".venv" / "lib").glob("python*/site-packages"))))
    import pefile

    pe = pefile.PE(str(exe), fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    return [
        (base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize, s.Name.rstrip(b"\0").decode())
        for s in pe.sections
        if s.Characteristics & 0x20000000
    ]


def symbolize(run: Path, report_dir: Path) -> str:
    report = json.loads((report_dir / "report.json").read_text())
    halt = report.get("halt")
    lines = [f"run: {run}", f"virtual time: {report.get('virtual_s')} s, frames: {report.get('frames_presented')}"]
    names = LinkerMap(run / "runblack.map")
    ranges = code_ranges(run / "runblack.exe")

    def section(address: int) -> str:
        return next((n for lo, hi, n in ranges if lo <= address < hi), "")

    def where(address: int) -> str:
        return f"{names.name(address)} [{section(address)}]" if section(address) else f"0x{address:08x}"

    lines.append(f"stop: {json.dumps(report.get('stop'))}")
    lines.append("threads:")
    for thread in report.get("threads", []):
        if not thread.get("internal"):
            lines.append(f"  {thread['tid']}: {thread['state']}, at {where(thread['eip'])}")
            # Code addresses on the stack, nearest first: return addresses, give or take stale ones.
            calls = [value for value in thread.get("stack", []) if section(value)][:STACK_CALLERS]
            lines.extend(f"      {where(value)}" for value in calls)
    if not halt or halt.get("reason") != "fatal":
        lines.append(f"no crash (halt: {json.dumps(halt) if halt else 'none'})")
        return "\n".join(lines) + "\n"

    detail = halt.get("detail", "")
    lines.append(f"crash: {detail}")
    m = re.search(r" at 0x([0-9a-f]+)", detail)
    if m:
        address = int(m[1], 16)
        lines.append(f"  in {names.name(address)} [{section(address) or 'not code'}]")
    regs = halt.get("regs", {})
    lines.append("registers: " + " ".join(f"{k}={v:08x}" for k, v in regs.items() if k[0] == "e" and isinstance(v, int)))
    lines.append("recent API calls (oldest first):")
    calls = halt.get("recent_apis", [])
    # What the exception handler called after the fault says nothing about the crash.
    handler = next((i for i, c in enumerate(calls) if c["api"] == UNHANDLED_EXCEPTION_FILTER), len(calls))
    for call in calls[:handler][-RECENT_APIS:]:
        caller = call.get("caller", 0)
        where = names.name(caller) if section(caller) else f"0x{caller:x}"
        lines.append(f"  {call['api']}({', '.join(hex(a) for a in call.get('args', [])[:4])}) from {where}")
    lines.append("code addresses on the stack:")
    for value in halt.get("stack", []):
        if section(value):
            lines.append(f"  0x{value:08x} {names.name(value)} [{section(value)}]")
    return "\n".join(lines) + "\n"


def report(run: Path, report_dir: Path) -> None:
    text = symbolize(run, report_dir)
    (report_dir / "crash.txt").write_text(text)
    sys.stdout.write(text)


def drydock_args(run: Path, overlay: Path, artifacts: Path):
    return [
        str(DRYDOCK), "run",
        "--exe", str(run / "runblack.exe"),
        "--root", str(GAME_DIR),
        "--overlay", str(overlay),
        "--artifacts", str(artifacts),
    ] + (["--refresh-hz", (run / "refresh-hz").read_text().strip()] if (run / "refresh-hz").exists() else [])


def play(args) -> None:
    run = RUNS / time.strftime("%Y%m%d-%H%M%S")
    run.mkdir(parents=True)
    if args.exe:
        shutil.copy(args.exe, run / "runblack.exe")
    elif args.no_build:
        latest = latest_run(exclude=run)
        shutil.copy(latest / "runblack.exe", run)
        shutil.copy(latest / "runblack.map", run)
    else:
        build(Path(args.decomp), run)
    if args.refresh_hz:
        (run / "refresh-hz").write_text(f"{args.refresh_hz}\n")
    OVERLAY.mkdir(parents=True, exist_ok=True)
    shutil.copytree(OVERLAY, run / "overlay-start")
    drydock = subprocess.Popen(drydock_args(run, OVERLAY, run) + ["--mode", "play", "--pacing", "realtime"])
    while True:
        try:
            drydock.wait()
            break
        except KeyboardInterrupt:
            # The terminal interrupts drydock too, which stops the session and writes its report.
            print("waiting for drydock's report (Ctrl-C again to stop it at once)", file=sys.stderr)
    if not (run / "report.json").exists():
        sys.exit(f"drydock exited ({drydock.returncode}) without a report")
    report(run, run)


def replay(args) -> None:
    run = Path(args.run).resolve() if args.run else latest_run()
    previous = json.loads((run / "report.json").read_text())
    overlay = run / "replay-overlay"
    shutil.rmtree(overlay, ignore_errors=True)
    shutil.copytree(run / "overlay-start", overlay)
    artifacts = run / "replay"
    seconds = float(previous.get("virtual_s") or 0) + REPLAY_MARGIN_SECONDS
    subprocess.run(
        drydock_args(run, overlay, artifacts)
        + ["--mode", "headless", "--no-persist", "--audio", "discard", "--seconds", str(seconds),
           "--replay-input", str(run / "provenance.json")]
    )
    report(run, artifacts)


def latest_run(exclude: Path = None) -> Path:
    runs = sorted(p for p in RUNS.iterdir() if p.is_dir() and p.name[0].isdigit() and p != exclude)
    if not runs:
        sys.exit(f"no runs in {RUNS}")
    return runs[-1]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("play")
    p.add_argument("--no-build", action="store_true", help="rerun the latest run's executable")
    p.add_argument("--decomp", default=str(DECOMP), help="bw1-decomp checkout to build")
    p.add_argument("--refresh-hz", type=int, help="display refresh rate drydock emulates (default 60); "
                   "fewer frames to draw makes play faster. Kept in the run, so replays use it too")
    p.add_argument("--exe", help="play this executable (such as the original) instead of building one")
    p.set_defaults(func=play)
    p = sub.add_parser("replay")
    p.add_argument("run", nargs="?")
    p.set_defaults(func=replay)
    p = sub.add_parser("symbolize")
    p.add_argument("run", nargs="?")
    p.set_defaults(func=lambda a: report(*[Path(a.run) if a.run else latest_run()] * 2))
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
