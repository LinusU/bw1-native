#!/usr/bin/env python3
"""Record live Drydock input at presentation boundaries or compare frame recordings."""
import argparse
import contextlib
from concurrent.futures import ThreadPoolExecutor
import hashlib
import html
from itertools import zip_longest
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops, ImageStat

from drydock import DRYDOCK, GAME_DIR, OVERLAY, ROOT, RUNS
from x87_single import REPLAY_CALLS

ORIGINAL = ROOT.parent / "bw1-decomp/orig/BW1W120/runblack-decrypted.exe"
RECORDINGS = ROOT / "local/frame-recordings"
CAMPAIGNS = ROOT / "local/frame-campaigns"

# Where the original keeps what BW1_STATE_LOG has for the native build: a pointer to the game, its two
# random seeds and turn, and the index of the C runtime's thread data, with the seed of rand().
GAME = 0x00D0195C
GAME_STATE = 0x00205A38
RUNTIME_DATA_INDEX = 0x00C30034
RUNTIME_DATA_SEED = 0x14
THREAD_LOCAL_STORAGE = 0xE10
STATES = ("random seed", "local random seed", "game turn", "rand() seed")
# Starting and stopping the mixer's DirectSound buffer (see compat/src/qmixer.cpp).
MIXER_CALLS = (0x1802897B, 0x18028BDD)
# The mouse thread starts to look where the cursor is (see compat/src/frame_replay.h).
CURSOR_POLL = 0x007DBD80
# How much pictures may differ and still be close: all of it, and the worst square of BLOCK pixels in one colour.
MOST_RMSE = 0.1
BLOCK = 16
MOST_BLOCK = 0.08
# For an x86 game that waits with its presentations and clock reads: fast enough that it is never late.
HELD_MIPS = 100_000


def saved_overlay(recording):
    """Only import the final state. The starting copy belongs to replay."""
    if re.fullmatch(r"[0-9]{8}-[0-9]{6}", str(recording)):
        recording = RECORDINGS / recording
    folder = recording_folder(recording)
    overlay = folder / "overlay-end"
    if not (folder / "frames.json").is_file() or not (overlay / "overlay.json").is_file():
        raise ValueError(f"No completed ending save in {folder}. Choose a recording made with --fresh or --campaign.")
    return overlay


@contextlib.contextmanager
def campaign_profile(name, fresh, resume):
    """A stable writable profile independent of the lifetime of individual recordings."""
    if not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,63}", name):
        raise ValueError("Use lowercase letters, digits, hyphens or underscores for the campaign name")
    campaign = CAMPAIGNS / name
    campaign.mkdir(parents=True, exist_ok=True)
    overlay = campaign / "overlay"
    history = campaign / "recordings.txt"
    if campaign.is_symlink() or overlay.is_symlink() or history.is_symlink():
        raise ValueError(f"Refusing a linked campaign path in {campaign}")
    with history.open("a") as log:
        if os.name == "posix":
            import fcntl
            try:
                fcntl.flock(log, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise ValueError(f"Campaign {name} is already running") from None
        if overlay.exists():
            if fresh or resume is not None:
                raise ValueError(f"Campaign {name} already exists. Continue it with record --campaign {name}")
            if log.tell() and not (overlay / "overlay.json").is_file():
                raise ValueError(f"Missing save manifest for campaign {name}. Check {history} for backups.")
        elif log.tell():
            raise ValueError(f"Missing save folder for campaign {name}. Check {history} for backups.")
        elif resume is not None:
            with tempfile.TemporaryDirectory(dir=campaign) as temp:
                shutil.copytree(saved_overlay(resume), Path(temp) / "seed")
                (Path(temp) / "seed").rename(overlay)
        else:
            overlay.mkdir()
        yield overlay, log


def record(args):
    if not 1 <= args.refresh_hz <= 240 or args.every <= 0:
        raise ValueError("Expected 1–240 Hz and a positive capture interval")
    if args.campaign is not None:
        with campaign_profile(args.campaign, args.fresh, args.resume) as (overlay, log):
            folder = record_session(args, overlay)
            if not (overlay / "overlay.json").is_file():
                raise RuntimeError(f"No saved overlay for campaign {args.campaign}. Check {overlay}")
            shutil.copytree(overlay, folder / "overlay-end")
            print(folder.name, file=log, flush=True)
            print(f"Continue with .venv/bin/python tools/frame_replay.py record --campaign {args.campaign}")
    else:
        separate = args.fresh or args.resume is not None
        folder = record_session(args, None if separate else OVERLAY)
        if separate:
            print(f"Continue with .venv/bin/python tools/frame_replay.py record --resume {folder.name}")


def record_session(args, overlay):
    folder = RECORDINGS / time.strftime("%Y%m%d-%H%M%S")
    folder.mkdir(parents=True)
    if overlay is None:
        overlay = folder / "overlay-end"
        if args.resume is not None:
            shutil.copytree(saved_overlay(args.resume), overlay)
    overlay.mkdir(parents=True, exist_ok=True)
    shutil.copytree(overlay, folder / "overlay-start")
    print(f"Recording in {folder}\nSaves in {overlay}", flush=True)
    cmd = [DRYDOCK, "run", "--mode", "play", "--pacing", "realtime", "--exe", ORIGINAL,
           "--root", GAME_DIR, "--overlay", overlay, "--artifacts", folder,
           "--refresh-hz", str(args.refresh_hz), "--record-frames", str(args.every)]
    with subprocess.Popen(cmd) as proc:
        while True:
            try:
                status = proc.wait()
                break
            except KeyboardInterrupt:
                print("Waiting for Drydock to save the recording…", flush=True)
    if status or not (folder / "frames.json").is_file():
        raise RuntimeError(f"Drydock did not finish recording. Check {folder}")
    data = load_recording(folder)
    print(f"Saved {data['frames']} frames and {len(data['inputs'])} batches in {folder}")
    print(f"Compare with .venv/bin/python tools/frame_replay.py compare {folder.relative_to(ROOT)}")
    return folder


def recording_folder(path):
    if path == Path("latest"):
        manifests = sorted(RECORDINGS.glob("????????-??????/frames.json"))
        if not manifests:
            raise ValueError("No completed frame recordings")
        return manifests[-1].parent
    return path.resolve(strict=True)


@contextlib.contextmanager
def session(work, overlay, hz, exe, timeline=None, **more):
    """Run on a disposable overlay. Never let a replay write to the source profile."""
    with tempfile.TemporaryDirectory(dir=work) as temp, (work / "drydock.log").open("w") as log:
        private = Path(temp) / "overlay"
        shutil.copytree(overlay, private)
        proc = subprocess.Popen([DRYDOCK, "serve", "--stdio"], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=log, text=True)
        seq = 0

        def call(method, **params):
            nonlocal seq
            seq += 1
            request = dict(id=seq, method=method, params=params)
            proc.stdin.write(json.dumps(request) + "\n")
            proc.stdin.flush()
            line = proc.stdout.readline()
            if not line:
                raise RuntimeError(f"Drydock stopped during {method}, see {log.name}")
            reply = json.loads(line)
            if "error" in reply or reply["id"] != seq:
                raise RuntimeError(f"{method}: {reply}")
            return reply["result"]

        try:
            options = {"replay_input": str(timeline), **more} if timeline else more
            call("open", exe=str(exe.resolve()), root=str(GAME_DIR.resolve()), overlay=str(private),
                 no_persist=True, audio="discard", refresh_hz=hz, artifacts=str(work), **options)
            yield call
        finally:
            if proc.poll() is None:
                with contextlib.suppress(Exception):
                    call("shutdown")
            proc.stdin.close()
            proc.stdout.close()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def advance(call, frame, timeout=30):
    result = call("run", frames=1, seconds=timeout)
    if result["stop"] == {"Exited": {"code": 0}}:
        return None
    if result["frames_presented"] != frame or "Presented" not in result["stop"]:
        raise RuntimeError(f"Expected presentation {frame}, got {result}")
    return round(result["virtual_s"] * 1_000_000_000)


def measure(run, work, exe=ORIGINAL):
    """Measure actual presentation boundaries on the original with unmodified timed input."""
    timeline = run / "provenance.json"
    hz = int((run / "refresh-hz").read_text()) if (run / "refresh-hz").exists() else 60
    stop = json.loads((run / "report.json").read_text())["virtual_s"] + 15
    with session(work, run / "overlay-start", hz, exe, timeline) as call, \
            (work / "present-ns.txt").open("x") as stream:
        frame = 1
        while True:
            ns = advance(call, frame)
            if ns is None:
                break
            if ns > stop * 1e9:
                raise RuntimeError("The timed recording did not exit on the original")
            print(ns, file=stream)
            if frame % 300 == 0:
                stream.flush()
                print(f"{run.name}: {frame} frames, {ns / 1e9:.2f}s", flush=True)
            frame += 1
    print(f"{run.name}: original exited after {frame - 1} presentations", flush=True)


def batch(events):
    """Sample motion once, sum wheel travel, and keep ordered digital edges (including fast taps)."""
    motion = None
    wheel = 0
    edges = []
    for event in events:
        kind = event["type"]
        if kind == "mouse_move":
            motion = event
        elif kind == "mouse_rel":
            if motion is None:
                motion = dict(type="mouse_rel", dx=0, dy=0)
            x, y = ("dx", "dy") if motion["type"] == "mouse_rel" else ("x", "y")
            motion = {**motion, x: motion[x] + event["dx"], y: motion[y] + event["dy"]}
        elif kind == "wheel":
            wheel += event["delta"]
        elif kind in ("key", "mouse_button", "focus"):
            edges.append(event)
        else:
            raise ValueError(f"Unknown input: {event}")
    return ([motion] if motion else []) + edges + ([dict(type="wheel", delta=wheel)] if wheel else [])


def convert(run, work):
    """Input slot 0 precedes the first presentation. Slot N follows presentation N."""
    from bisect import bisect_right
    ns = [int(s) for s in (work / "present-ns.txt").read_text().splitlines()]
    if not ns or ns != sorted(ns):
        raise ValueError("Invalid presentation times")
    data = json.loads((run / "provenance.json").read_text())
    frames = {}
    for entry in sorted(data["input_timeline"], key=lambda e: e["at_ns"]):
        slot = bisect_right(ns, entry["at_ns"])
        frames.setdefault(slot, []).append(entry["ev"])
    recording = dict(format="bw1-frames-1", refresh_hz=int((run / "refresh-hz").read_text())
                     if (run / "refresh-hz").exists() else 60, double_clicks=data.get("double_clicks", False),
                     frames=len(ns), inputs=[dict(after=k, events=batch(v)) for k, v in frames.items()])
    with (work / "frames.json").open("x") as f:
        json.dump(recording, f, separators=(",", ":"))
    shutil.copytree(run / "overlay-start", work / "overlay-start")
    return recording


def capture_frames(count, interval):
    if interval <= 0 or count <= 0:
        raise ValueError("Frame count and interval must be positive")
    return list(range(interval, count + 1, interval)) or [count]


def state_addresses(exe):
    """GAME and RUNTIME_DATA_INDEX of an executable. A rebuilt one can keep its data elsewhere, as its linker map says."""
    if exe == ORIGINAL:
        return GAME, RUNTIME_DATA_INDEX
    symbols = dict(re.findall(r"^ \w{4}:\w{8}\s+(\S+)\s+(\w{16})\s", exe.with_suffix(".map").read_text(errors="replace"), re.M))
    return int(symbols["?g_game@GGame@@2PAV1@A"], 16), int(symbols["___tlsindex"], 16)


def original_state(call, game_pointer=GAME, runtime_data_index=RUNTIME_DATA_INDEX):
    """The random numbers and turn of the original, as in the native build's BW1_STATE_LOG."""
    def words(address, count=1):
        return struct.unpack(f"<{count}I", bytes.fromhex(call("memory.read", addr=address, len=4 * count)["hex"]))

    game, = words(game_pointer)
    state = words(game + GAME_STATE, 3) if game else (0, 0, 0)
    index, = words(runtime_data_index)
    thread = call("regs.get")["regs"]["fs_base"]
    data, = words(thread + THREAD_LOCAL_STORAGE + 4 * index) if index < 64 else (0,)
    return *state, words(data + RUNTIME_DATA_SEED)[0] if data else 0


def original(recording, folder, out, captures, limit, exe, exact=False, side="Original", **options):
    # Load only the original double-click setting. All actual events come from frame slots.
    seed = out / "settings.json"
    seed.write_text(json.dumps(dict(double_clicks=recording["double_clicks"], events=[])))
    inputs = {x["after"]: x["events"] for x in recording["inputs"]}
    if exact and not options:
        calls = ",".join(f"{address:x}" for address in (*REPLAY_CALLS.values(), *MIXER_CALLS, CURSOR_POLL))
        options = dict(log_clock_reads=str(out / "clock-reads.bin"), log_calls=calls)
    addresses = state_addresses(exe) if exact else ()
    with session(out, folder / "overlay-start", recording["refresh_hz"], exe, seed, **options) as call, \
            (out / "present-ns.txt").open("x") as times, \
            (out / "state.txt").open("x") if exact else contextlib.nullcontext() as states:
        frame = 0
        while frame < limit:
            if frame in inputs:
                call("input", events=inputs[frame])
            ns = advance(call, frame + 1)
            if ns is None:
                break
            frame += 1
            print(ns, file=times)
            if exact:
                print(frame, *original_state(call, *addresses), file=states)
            if frame in captures:
                call("screenshot", path=str(out / f"{frame:08d}.png"))
                print(f"{side}: frame {frame}, {ns/1e9:.2f}s", flush=True)
        return dict(frame=frame, stop="limit" if frame == limit else "exit")


def held(recording, folder, out, captures, limit, exe, reference):
    """Play an x86 executable on the clock of an earlier run, so that the speed of its code makes no difference."""
    side = out.name.capitalize()
    try:
        return original(recording, folder, out, captures, limit, exe, True, side, cpu_mips=HELD_MIPS,
                        present_times=str(reference / "present-ns.txt"), clock_reads=str(reference / "clock-reads.bin"))
    except RuntimeError as error:
        print(f"{side}: {error}", file=sys.stderr)
        return dict(frame=None, stop="error", detail=str(error))


def native_registry(overlay):
    """Translate Drydock's REGEDIT4 export to native records, without host profile settings."""
    path = overlay / "registry.reg"
    # A campaign's first recording starts without one.
    lines = path.read_text().splitlines() if path.exists() else ["REGEDIT4"]
    if not lines or lines[0] != "REGEDIT4":
        raise ValueError(f"Expected a Drydock registry export in {path}")
    # The native registry starts with version 120, as installed. Without one, the game shows 1.00; a
    # recorded version replaces this record.
    key = r"Software\Lionhead Studios Ltd\Black & White".encode().hex()
    records = [f"value CU {key} {b'GameVersion'.hex()} 4 {(100).to_bytes(4, 'little').hex()}\n"]
    prefix = None
    for line in lines[1:]:
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            hive, _, key = line[1:-1].partition("\\")
            root = {"HKEY_CURRENT_USER": "CU", "HKEY_LOCAL_MACHINE": "LM"}.get(hive)
            prefix = f"{root} {key.encode().hex()}" if root and key else None
            if prefix:
                records.append(f"key {prefix}\n")
            continue
        if not prefix:
            continue
        match = re.fullmatch(r'(@|"(?:\\.|[^"\\])*")=(.*)', line)
        if not match:
            raise ValueError(f"Invalid registry entry in {path}")
        name, raw = match.groups()
        name = "" if name == "@" else json.loads(name, strict=False)
        if name.casefold() == "gamedir":
            continue  # Keep the native runner's private working directory.
        if raw.startswith('"'):
            kind, data = 1, json.loads(raw, strict=False).encode("ascii") + b"\0"
        elif raw.startswith("dword:"):
            kind, data = 4, int(raw[6:], 16).to_bytes(4, "little")
        elif binary := re.fullmatch(r"hex(?:\(([0-9a-f]+)\))?:(.*)", raw):
            kind = int(binary[1] or "3", 16)
            data = bytes.fromhex(binary[2].replace(",", ""))
        else:
            raise ValueError(f"Unsupported registry value in {path}")
        records.append(f"value {prefix} {name.encode().hex() or '-'} {kind} {data.hex() or '-'}\n")
    return "".join(records)


def scratch(game, overlay):
    """Populate only a new, private game directory. Apply the recording's starting saves."""
    game.mkdir()
    for name in ("Audio", "Online Maps", "Plug Ins"):
        (game / name).symlink_to((GAME_DIR / name).resolve(), target_is_directory=True)
    for name in ("Data", "Scripts"):
        src = GAME_DIR / name
        if src.is_symlink() or any(p.is_symlink() for p in src.rglob("*")):
            raise ValueError(f"Refusing linked files in {src}")
        # Clone large writable trees on APFS. Other filesystems can use normal copies.
        if sys.platform == "darwin" and src.stat().st_dev == game.stat().st_dev:
            subprocess.run(["cp", "-cR", src, game], check=True)
        else:
            shutil.copytree(src, game / name)
    for p in GAME_DIR.iterdir():
        if p.is_file() and not p.name.startswith(".") and p.name.casefold() != "bw1-registry.txt":
            shutil.copy2(p, game / p.name)
    (game / "Profiles").mkdir()
    (game / "bw1-registry.txt").write_text(native_registry(overlay))
    for name in ("MemoryLeaks.txt", "inetlog.txt"):
        (game / name).touch(exist_ok=True)
    index = overlay / "overlay.json"
    if not index.exists():
        return
    entries = json.loads(index.read_text())
    for key, entry in sorted(entries.items()):
        if not key.startswith("C:\\GAME\\"):
            continue
        parts = key.split("\\")
        if parts[2] not in ("PROFILES", "SCRIPTS", "DATA", "MEMORYLEAKS.TXT", "INETLOG.TXT", "BW1-REGISTRY.TXT"):
            continue
        target = game
        for n in range(2, len(parts)):
            meta = entries.get("\\".join(parts[:n + 1]), {})
            name = parts[n]
            if isinstance(meta, dict):
                name = (meta.get("Dir") or meta.get("File") or {}).get("name", name)
            if name in ("", ".", "..") or "/" in name or "\\" in name:
                raise ValueError(f"Invalid overlay component {name!r}")
            if n == 2 and name.upper() != parts[2]:
                raise ValueError(f"Unexpected overlay root {name!r}")
            # Most overlay paths omit metadata for existing directories such as Data/Textures.
            if target.is_dir() and not (target / name).exists():
                name = next((p.name for p in target.iterdir() if p.name.casefold() == name.casefold()), name)
            target /= name
        if not target.resolve().is_relative_to(game.resolve()) or target.is_symlink():
            raise ValueError(f"Unsafe overlay path {key}")
        if entry == "Deleted":
            if target.is_dir():
                shutil.rmtree(target)
            elif target.is_file():
                target.unlink()
        elif "Dir" in entry:
            target.mkdir(parents=True, exist_ok=True)
        elif "File" in entry:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(overlay / "files" / key.encode().hex(), target)


def reference_clock(path, stop, limit, hz):
    """Use only the original's frame replay times, never the pre-conversion timeline."""
    if not path.is_file():
        raise ValueError("Reference has no presentation times. Run compare again without --reference.")
    times = [int(value) for value in path.read_text().splitlines()]
    if not times or len(times) != stop["frame"] or len(times) > limit:
        raise ValueError("Reference clock length disagrees with the original replay")
    previous = 0
    for ns in times:
        if not 0 <= ns - previous <= 30_000_000_000:
            raise ValueError("Invalid reference clock interval")
        previous = ns
    # A natural exit can fall just short of the requested limit. No later
    # original timestamps exist, so let native finish at the nominal rate.
    times.extend(previous + n * 1_000_000_000 // hz for n in range(1, limit - len(times) + 1))
    return times


def native_script(recording, captures, limit, path, times=None):
    with path.open("x") as stream:
        version = "BW1FRAMES1" if times is None else "BW1FRAMES2"
        print(version, limit, recording["refresh_hz"], int(recording["double_clicks"]), file=stream)
        if times is not None:
            for ns in times:
                print(ns, file=stream)
        for frame in captures:
            print(frame, "capture 0 0 0 0", file=stream)
        for slot in recording["inputs"]:
            if slot["after"] >= limit:
                break
            for event in slot["events"]:
                match event["type"]:
                    case "mouse_move":
                        args = ("move", event["x"], event["y"])
                    case "mouse_rel":
                        args = ("relative", event["dx"], event["dy"])
                    case "wheel":
                        args = ("wheel", event["delta"])
                    case "mouse_button":
                        args = ("button", event["button"], event["down"])
                    case "focus":
                        args = ("focus", event["active"])
                    case "key":
                        args = ("key", event["vk"], event["scan"], event.get("extended", False), event["down"])
                    case _:
                        raise ValueError(event)
                print(slot["after"], args[0], *map(int, args[1:]), *([0] * (5 - len(args))), file=stream)


def native(recording, folder, out, captures, limit, build, timeout, *, trace=False, times=None, clock_reads=None):
    script = out / "input.txt"
    native_script(recording, captures, limit, script, times)
    # Give tools/run.py its own log and crash paths even when two runs share a build.
    runner = out / "runner"
    runner.mkdir()
    (runner / "blackandwhite").symlink_to((build / "blackandwhite").resolve(strict=True))
    with tempfile.TemporaryDirectory(dir=out) as temp:
        game = Path(temp) / "game"
        scratch(game, folder / "overlay-start")
        env = dict(os.environ, BW1_GAME_DIR=str(game), BW1_REGISTRY_FILE=str(game / "bw1-registry.txt"),
                   BW1_FRAME_REPLAY=str(script), BW1_HEADLESS="1", SDL_AUDIO_DRIVER="dummy")
        env.pop("BW1_INPUT_SCRIPT", None)
        if trace:
            env["BW1_SCRIPT_LOG"] = "1"
        if clock_reads:
            # Drydock's local time is UTC.
            env.update(BW1_CLOCK_READS=str(clock_reads), BW1_STATE_LOG=str(out / "state.txt"), TZ="UTC")
        cmd = [sys.executable, ROOT / "tools/run.py", "--build", runner, "--game-dir", game,
               "--timeout", str(timeout), "--json"]
        result = subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True, env=env)
        (out / "result.json").write_text(result.stdout)
        info = json.loads(result.stdout)
        print(f"Native: {info['outcome']}, {info['seconds']}s. Log: {info['log']}", flush=True)
        log = Path(info["log"]).read_text(errors="replace")
        if "bw1-frame: frame limit reached" in log and info["outcome"] == "EXIT":
            return dict(frame=limit, stop="limit")
        match = re.search(r"bw1-frame: exited at (\d+)", log)
        if match and info["outcome"] == "EXIT":
            return dict(frame=int(match[1]), stop="exit")
        return dict(frame=None, stop="error", detail=info["detail"] or info["outcome"])


def load_recording(folder):
    data = json.loads((folder / "frames.json").read_text())
    if data["format"] not in ("bw1-frames-1", "drydock-frames-1") or type(data["double_clicks"]) is not bool:
        raise ValueError("Unsupported recording")
    for field in ("refresh_hz", "frames"):
        if type(data[field]) is not int or not 1 <= data[field] <= 0xffffffff:
            raise ValueError(f"Invalid {field}")
    last = -1
    for slot in data["inputs"]:
        frame = slot["after"]
        if type(frame) is not int or not last < frame <= data["frames"]:
            raise ValueError(f"Duplicate, unordered or out-of-range slot {frame}")
        if batch(slot["events"]) != slot["events"]:
            raise ValueError(f"Expected coalesced input at frame {frame}")
        last = frame
    return data


def compare_pair(out, frame, tested="native"):
    paths = [out / side / f"{frame:08d}.png" for side in ("original", tested)]
    missing = [p.parent.name for p in paths if not p.is_file()]
    if missing:
        return dict(frame=frame, status="missing", missing=missing)
    try:
        with Image.open(paths[0]) as a, Image.open(paths[1]) as b:
            if a.size != b.size:
                return dict(frame=frame, status="size mismatch", sizes=[a.size, b.size])
            diff = ImageChops.difference(a.convert("RGB"), b.convert("RGB"))
    except OSError as exc:
        return dict(frame=frame, status="unreadable", detail=str(exc))
    rmse = (sum(x*x for x in ImageStat.Stat(diff).rms) / 3) ** 0.5 / 255
    # The mean of a whole picture hides something small that is missing, but not that of a block.
    blocks = diff.resize([-(-side // BLOCK) for side in diff.size], Image.Resampling.BOX)
    block = max(high for _, high in blocks.getextrema()) / 255
    diff.save(out / "diff" / paths[0].name)
    status = "different" if rmse > MOST_RMSE or block > MOST_BLOCK else "close"
    return dict(frame=frame, status=status, rmse=rmse, block=block)


def reference_id(folder, captures, limit, exe=ORIGINAL):
    """Identify the input, starting saves, reference executable and capture schedule."""
    digest = hashlib.sha256(json.dumps([limit, captures]).encode())
    overlay = folder / "overlay-start"
    paths = [exe, folder / "frames.json"] + sorted(p for p in overlay.rglob("*") if p.is_file())
    for path in paths:
        name = path.relative_to(folder) if path != exe else path.name
        digest.update(str(name).encode() + b"\0")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def compare_x86(recording, folder, out, captures, limit, exe, previous, identity):
    """Play the original freely for its clock, then hold the original and our build to it alike.

    Holding a game moves its main thread against its sound threads, which changes some random numbers. So our
    build is compared with the original that was held as well.
    """
    free = out / "free"
    free.mkdir()
    known = json.loads((previous / "report.json").read_text())["runs"] if previous else {}
    if previous:
        side = "free" if "free" in known else "original"
        stops = dict(free=reuse_original(previous, free, captures, identity, side))
    else:
        stops = dict(free=original(recording, folder, free, captures, limit, ORIGINAL, True))
    if "free" in known:
        stops["original"] = reuse_original(previous, out / "original", captures, identity)
    with ThreadPoolExecutor(2) as pool:
        games = dict(original=ORIGINAL, rebuilt=exe)
        jobs = {side: pool.submit(held, recording, folder, out / side, captures, limit, game, free)
                for side, game in games.items() if side not in stops}
        return stops | {side: job.result() for side, job in jobs.items()}


def reuse_original(previous, out, captures, identity, side="original"):
    data = json.loads((previous / "report.json").read_text())
    stop = data["runs"][side]
    if data["reference_id"] != identity or stop["stop"] not in ("exit", "limit"):
        raise ValueError("Reference run failed or does not match the recording and capture schedule")
    for name in ("present-ns.txt", "clock-reads.bin", "state.txt"):
        log = previous / side / name
        if log.is_file():
            shutil.copyfile(log, out / name)
    for frame in captures:
        if frame <= stop["frame"]:
            shutil.copyfile(previous / side / f"{frame:08d}.png", out / f"{frame:08d}.png")
    return stop


def compare_states(out, tested="native"):
    """The number of frames that both games logged, with the first in which each of STATES differs or None."""
    logs = []
    for side in ("original", tested):
        rows = [line.split() for line in (out / side / "state.txt").read_text().splitlines()]
        if [row[0] for row in rows] != [str(frame) for frame in range(1, len(rows) + 1)]:
            raise ValueError(f"The {side} replay skipped frames in its state log")
        logs.append(rows)
    first = {name: next((frame for frame, (a, b) in enumerate(zip(*logs), 1) if a[i] != b[i]), None)
             for i, name in enumerate(STATES, 1)}
    return dict(frames=min(map(len, logs)), first_difference=first)


def live_reference(folder, out, times, frames, side="original"):
    """Compare the original replay with exactly what Drydock recorded during play."""
    (out / "live").mkdir()
    path = out / side / "present-ns.txt"
    replayed = [int(x) for x in path.read_text().splitlines()] if path.exists() else []
    first = next((i for i, (a, b) in enumerate(zip_longest(times, replayed), 1) if a != b), None)
    status = {}
    for frame in frames:
        name = f"{frame:08d}.png"
        live, original = folder / "live" / name, out / side / name
        if live.is_file():
            shutil.copyfile(live, out / "live" / name)
        try:
            with Image.open(live) as a, Image.open(original) as b:
                equal = a.size == b.size and not ImageChops.difference(a.convert("RGB"), b.convert("RGB")).getbbox()
            status[frame] = "identical" if equal else "different"
        except OSError:
            status[frame] = "missing or unreadable"
    matches = sum(v == "identical" for v in status.values())
    return dict(first_clock_difference=first, identical=matches, requested=len(frames),
                verified=first is None and matches == len(frames), images=status)


def report(out, captures, limit, stops, identity, clock="fixed", live=None, states=None):
    (out / "diff").mkdir(exist_ok=True)
    tested = next(side for side in stops if side not in ("original", "free"))
    rows = [compare_pair(out, frame, tested) for frame in captures]
    compared = sum("rmse" in r for r in rows)
    close = sum(r["status"] == "close" for r in rows)
    complete = all(side["stop"] == "limit" for side in stops.values())
    result = dict(reference_id=identity, clock=clock, limit=limit, runs=stops, requested=len(rows), compared=compared, close=close,
                  complete=complete, samples=rows)
    if states:
        result["states"] = states
        agreement = " · ".join(f"{name}: {f'differs from frame {frame}' if frame else 'equal'}"
                               for name, frame in states["first_difference"].items())
        agreement = f"Original vs {tested} in {states['frames']} of {limit} frames · {agreement}"
        print(agreement, flush=True)
    if live:
        result["live"] = live
        timing = (f"First timestamp difference at frame {live['first_clock_difference']}"
                  if live["first_clock_difference"] else f"All {limit} timestamps match")
        verification = f"Live vs original replay · {live['identical']}/{live['requested']} RGB captures identical. {timing}."
        print(verification, flush=True)
    (out / "report.json").write_text(json.dumps(result, indent=2) + "\n")
    summary = f"{close} close pairs out of {compared} compared, {len(rows)} requested"
    print(summary, flush=True)
    for side, stop in stops.items():
        print(f"{side}: {stop['stop']} at {stop['frame']} of {limit}", flush=True)
    with (out / "index.html").open("w") as page:
        page.write("""<!doctype html><meta charset="utf-8"><title>BW1 frame comparison</title>
<style>body{background:#15171a;color:#eee;font:16px system-ui;margin:2em}
table{width:100%;border-spacing:8px;table-layout:fixed}td,th{text-align:left}
thead th{position:sticky;top:0;background:#15171a;padding:.7em 0}
img{width:100%;display:block}.close{color:#92dab6}th{color:#ffb98c}</style>
<h1>BW1 frame comparison</h1>""")
        page.write(f"<p>{summary}. Close means RGB RMSE ≤ 0.1.</p>")
        page.write(f"<p>{tested.capitalize()} replay clock · {html.escape(clock)}</p>")
        if states:
            page.write(f"<p>{html.escape(agreement)}</p>")
        for side, stop in stops.items():
            label = f"{side.capitalize()} · {stop['stop']} at {stop['frame']} / {limit}"
            page.write(f"<p>{html.escape(label)} {html.escape(stop.get('detail', ''))}</p>")
        columns = {"original": "Original replay", tested: tested.capitalize(), "diff": "Absolute difference"}
        if "free" in stops:
            columns = {"free": "Original replay", **columns, "original": "Original, held", tested: f"{tested.capitalize()}, held"}
        if live:
            page.write(f"<p>{verification}</p>")
            columns = {"live": "Recorded original", **columns}
        page.write("<table><thead><tr>" + "".join(f"<th>{label}</th>" for label in columns.values()) + "</tr></thead>")
        for row in rows:
            frame = row["frame"]
            score = f" · RMSE {row['rmse']:.4f} · worst block {row['block']:.4f}" if "rmse" in row else ""
            if live and frame in live["images"]:
                score += f" · Live vs original replay · {live['images'][frame]}"
            page.write(f'<tr><th colspan="{len(columns)}" class="{row["status"]}">Frame {frame} · {row["status"]}{score}</th></tr><tr>')
            for side in columns:
                src = f"{side}/{frame:08d}.png"
                image = f'<a href="{src}"><img loading="lazy" src="{src}" alt="{side}"></a>'
                page.write("<td>" + (image if (out / src).is_file() else "Unavailable") + "</td>")
            page.write("</tr>")
        page.write("</table>")
    print(out / "index.html", flush=True)
    same = not states or states["frames"] == limit and not any(states["first_difference"].values())
    return complete and close == len(rows) and (live is None or live["verified"]) and same


def new_folder(path, source):
    path = path.resolve()
    for protected in (GAME_DIR, RUNS, ROOT / "local/play", source):
        if path.is_relative_to(protected.resolve()):
            raise ValueError(f"Use a new output directory outside {protected}")
    path.mkdir(parents=True)
    return path


def script_trace(run):
    # Strip only the wall-time column. Keep game turns, arguments and results.
    with (run / "runner/runs/last.log").open("rb") as log:
        for line in log:
            if line.startswith(b"[script] "):
                yield line.split(b" ", 2)[2]


def check_repeat(first, second, captures, stops):
    if stops[0] != stops[1] or stops[0]["stop"] not in ("exit", "limit"):
        raise ValueError(f"Native runs did not stop cleanly at the same frame: {stops}")
    visible = False
    for frame in captures:
        name = f"{frame:08d}.png"
        with Image.open(first / name) as a, Image.open(second / name) as b:
            x, y = a.convert("RGB"), b.convert("RGB")
            if x.size != y.size or ImageChops.difference(x, y).getbbox():
                raise ValueError(f"First different capture at frame {frame}")
            visible |= x.getbbox() is not None
    if not visible:
        raise ValueError("All captures are black")
    calls = 0
    for calls, (a, b) in enumerate(zip_longest(script_trace(first), script_trace(second)), 1):
        if a != b:
            raise ValueError(f"First different script call #{calls}: {a!r} vs {b!r}")
    return calls


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    play = commands.add_parser("record", help="Play the original in Drydock with input batched at each presentation")
    play.add_argument("--refresh-hz", type=int, default=30)
    play.add_argument("--every", type=int, default=1800, help="Capture frame one and every Nth frame")
    play.add_argument("--campaign", help="Start or continue a named profile across independent recordings")
    start = play.add_mutually_exclusive_group()
    start.add_argument("--fresh", action="store_true", help="Start empty. Never reset an existing campaign.")
    start.add_argument("--resume", type=Path, help="Copy a recording's ending save by ID, folder or latest")
    extract = commands.add_parser("extract", help="Measure the original playing a timed run")
    extract.add_argument("run", help="Run ID in local/runs")
    extract.add_argument("recording", type=Path, help="New directory for the recording")
    playback = argparse.ArgumentParser(add_help=False)
    playback.add_argument("recording", type=Path, help="Recording directory or latest")
    playback.add_argument("output", type=Path, nargs="?", help="New directory for captures, logs and reports")
    playback.add_argument("--every", type=int, help="Capture interval (defaults to the recording's interval or 1800)")
    playback.add_argument("--limit", type=int, help="Stop after this many frames")
    playback.add_argument("--build", type=Path, help="Native build directory (live recordings prefer build-frames)")
    playback.add_argument("--timeout", type=int, default=1800, help="Native wall time budget in seconds")
    compare = commands.add_parser("compare", parents=[playback], help="Replay the same frame batches on both games")
    compare.add_argument("--reference", type=Path, help="Reuse original images from an earlier comparison")
    compare.add_argument("--reference-clock", action="store_true",
                         help="Drive the native clock from the original's virtual time at each presentation")
    compare.add_argument("--rebuilt", type=Path, metavar="EXE",
                         help="Test this rebuilt x86 executable in Drydock instead of the native build. Implies --clock-reads.")
    compare.add_argument("--clock-reads", action="store_true",
                         help="Also repeat every clock read of the original, then compare random numbers and turns")
    commands.add_parser("repeat", parents=[playback], help="Check pixel and script equality on two native runs")
    args = parser.parse_args()
    if args.action == "record":
        record(args)
        return 0
    if args.action == "extract":
        run = (RUNS / args.run).resolve(strict=True)
        if run.parent != RUNS.resolve() or not (run / "provenance.json").is_file():
            raise ValueError("Expected a recorded session under local/runs")
        folder = new_folder(args.recording, run)
        measure(run, folder)
        recording = convert(run, folder)
        print(f"{recording['frames']} frames, {len(recording['inputs'])} input batches in {folder}")
        return 0

    folder = recording_folder(args.recording)
    recording = load_recording(folder)
    print(f"Recording · {folder}", flush=True)
    if args.output is None:
        args.output = ROOT / "local/frame-comparisons" / f"{folder.name}-{args.action}-{time.strftime('%Y%m%d-%H%M%S')}"
    limit = args.limit if args.limit is not None else recording["frames"]
    if limit > recording["frames"] or args.timeout <= 0:
        raise ValueError("Limit exceeds recording length or timeout is non-positive")
    live = recording["format"] == "drydock-frames-1"
    times = None
    captures = capture_frames(limit, args.every if args.every is not None else 1800)
    if live:
        interval = recording["capture_every"]
        if type(interval) is not int or interval <= 0:
            raise ValueError("Invalid live capture interval")
        live_frames = sorted({1, *range(interval, limit + 1, interval)})
        captures = sorted(set(live_frames).union(captures)) if args.every is not None else live_frames
        count = recording["frames"]
        recorded_times = reference_clock(folder / "present-ns.txt", dict(frame=count), count, recording["refresh_hz"])[:limit]
        times = recorded_times
    exe = args.rebuilt.resolve(strict=True) if args.action == "compare" and args.rebuilt else None
    if exe:
        args.clock_reads = True
    else:
        default = "build-frames" if live and (ROOT / "build-frames/blackandwhite").is_file() else "build"
        build = (args.build or ROOT / default).resolve(strict=True)
        (build / "blackandwhite").resolve(strict=True)
    if args.action == "repeat":
        out = new_folder(args.output, folder)
        runs = [out / "first", out / "second"]
        stops = []
        for run in runs:
            run.mkdir()
            stops.append(native(recording, folder, run, captures, limit, build, args.timeout, trace=True, times=times))
        calls = check_repeat(*runs, captures, stops)
        print(f"Matched {len(captures)} RGB captures, {calls} script calls, "
              f"{stops[0]['stop']} at {stops[0]['frame']} of {limit} frames")
        return 0
    identity = reference_id(folder, captures, limit)
    out = new_folder(args.output, folder)
    tested = "rebuilt" if exe else "native"
    for side in ("original", tested):
        (out / side).mkdir()
    stops = {}
    if args.reference and not exe:
        stops["original"] = reuse_original(args.reference, out / "original", captures, identity)
    if exe:
        stops = compare_x86(recording, folder, out, captures, limit, exe, args.reference, identity)
    elif args.reference_clock or args.clock_reads:
        if not args.reference:
            stops["original"] = original(recording, folder, out / "original", captures, limit, ORIGINAL,
                                         args.clock_reads)
        times = reference_clock(out / "original/present-ns.txt", stops["original"], limit, recording["refresh_hz"])
        reads = (out / "original/clock-reads.bin").resolve(strict=True) if args.clock_reads else None
        stops["native"] = native(recording, folder, out / "native", captures, limit, build, args.timeout, times=times,
                                 clock_reads=reads)
    else:
        with ThreadPoolExecutor(2) as pool:
            jobs = {}
            if not args.reference:
                jobs["original"] = pool.submit(original, recording, folder, out / "original", captures, limit, ORIGINAL)
            jobs["native"] = pool.submit(native, recording, folder, out / "native", captures, limit, build, args.timeout,
                                         times=times)
            for side, job in jobs.items():
                try:
                    stops[side] = job.result()
                except Exception as exc:
                    print(f"{side}: {exc}", file=sys.stderr)
                    stops[side] = dict(frame=None, stop="error", detail=str(exc))
    clock = ("every read of the original" if args.clock_reads else "reference" if args.reference_clock else
             "recorded" if live else "fixed")
    free = "free" if exe else "original"
    verification = live_reference(folder, out, recorded_times, live_frames, free) if live else None
    states = compare_states(out, tested) if args.clock_reads else None
    return 0 if report(out, captures, limit, stops, identity, clock, verification, states) else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
