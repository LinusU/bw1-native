#!/usr/bin/env python3
"""Runs the game in lockstep as the Unreal renderer does, without drawing anything.

It plays an input recording, keeps the retained scene, checks what the protocol promises
(src/bridge/native_wire.h) and prints how long the game takes for a step.

    .venv/bin/python tools/bridge_host.py --game-dir COPY --input local/recording.json \\
        --frames 3000 --picture 1000 --picture 3000 --out /tmp/pictures

The game saves into its directory, so give it a copy (cp -Rc is instant).
"""

import argparse
import array
import collections
import json
import math
import os
import pathlib
import signal
import socket
import struct
import subprocess
import sys
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent

STEP = struct.Struct("<4Id")
EVENT = struct.Struct("<I4i")
PRESENT = struct.Struct("<IIQd2I9I128s8f12fQ2if4i")
ENTITY = struct.Struct("<IiIIII12f2fI")
BONES = struct.Struct("<IiIII")
GESTURE = struct.Struct("<IiiI14f")
TRICON = struct.Struct("<2I4fI")
STRAND = struct.Struct("<I4fI")
POINT = struct.Struct("<3fI")
SHAPE = struct.Struct("<I3fI")
SKIN = struct.Struct("<3I")
LINE = struct.Struct("<512sI3f")
PROMPT = struct.Struct("<256s2f8I")
PLATE = struct.Struct("<4f2I")
LABEL = struct.Struct("<128s3f3I")
BALLOON = struct.Struct("<7f4I")
QUAD = struct.Struct("<12f8f4I3I")
RAIN = struct.Struct("<5f")
STEP_MAGIC, PRESENT_MAGIC = 0x32515742, 0x32505742
STEP_PICTURE, STEP_QUIT, STEP_GESTURES, STEP_TRICONS, STEP_SHAPES, STEP_STRANDS, STEP_OVERLAY = 1, 2, 4, 8, 16, 32, 64
STEP_EFFECTS, STEP_BALLOONS, STEP_ARENAS = 128, 512, 4096
ARENA = struct.Struct("<5fIf")
EFFECTS = 512
PICTURE, IN_GAME, RESET, PICTURE_ONLY, GESTURES, TRICONS, SHAPES, STRANDS, OVERLAY = 1, 2, 4, 8, 16, 32, 64, 128, 256
BALLOONS, ARENAS = 2048, 8192
MORPH, COLOUR, POSED = 1, 2, 4
HAND, ADVISOR = 0xB0000000, 0xC0000000
RIGID = 0.002  # How far an eye may move in the head, in metres.
GRACE = 0.05  # A frame that takes longer than this in real time moves the clock by itself.

assert PRESENT.size == 312 and ENTITY.size == 84 and STEP.size == 24 and EVENT.size == 20
assert GESTURE.size == 72 and TRICON.size == 28 and SHAPE.size == 20
assert LINE.size == 528 and PROMPT.size == 296 and PLATE.size == 24 and LABEL.size == 152 and BALLOON.size == 44
assert QUAD.size == 108


class Closed(Exception):
    pass


def png(path, width, height, rgba):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    rows = b"".join(b"\0" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


class Entity:
    def __init__(self, raw):
        self.raw = raw
        (self.id, self.mesh, self.mesh_key, self.object_type, self.flags, self.owner, *self.matrix, self.sink,
         self.cut, self.colour) = ENTITY.unpack(raw)


def inside(bone, point):
    """A point of the world in the space of a bone, by the inverse of its three axes."""
    x, y, z, at = bone[0:3], bone[3:6], bone[6:9], bone[9:12]

    def cross(a, b):
        return a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]

    def dot(a, b):
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]

    p = [a - b for a, b in zip(point, at)]
    yz = cross(y, z)
    volume = dot(x, yz)
    return dot(p, yz) / volume, dot(p, cross(z, x)) / volume, dot(p, cross(x, y)) / volume


def written(record, payload, at, count):
    """Records that start with a text."""
    return [(text.decode("utf-16le").split("\0")[0], *rest)
            for text, *rest in record.iter_unpack(payload[at:at + count * record.size])]


class Frame:
    """One Present and its payload."""

    def __init__(self, header, payload, seconds):
        self.seconds = seconds
        self.bytes = PRESENT.size + len(payload)
        f = PRESENT.unpack(header)
        (magic, self.flags, self.number, self.clock, self.width, self.height, aliases, entities, removed, bones,
         mists, lines, prompts, rings, glows, land) = f[:16]
        assert magic == PRESENT_MAGIC
        self.land = land.split(b"\0")[0].decode("latin1")
        self.eye, self.focus, self.fov, self.near = f[16:19], f[19:22], f[22], f[23]
        self.cursor_sets, self.cursor = f[36], f[37:39]
        self.bars, self.text_box = f[39], f[40:44]
        at = 0
        self.aliases = {}
        for _ in range(aliases):
            key, size = struct.unpack_from("<II", payload, at)
            self.aliases[key] = payload[at + 8:at + 8 + size]
            at += 8 + size
        self.entities = [Entity(payload[at + i * ENTITY.size:at + (i + 1) * ENTITY.size]) for i in range(entities)]
        at += entities * ENTITY.size
        self.removed = struct.unpack_from(f"<{removed}I", payload, at)
        at += removed * 4
        self.bones = {}
        self.bones_count = bones
        for _ in range(bones):
            id, mesh, key, flags, count = BONES.unpack_from(payload, at)
            at += BONES.size
            self.bones[id] = mesh, key, flags, array.array("f", payload[at:at + count * 48])
            at += count * 48
        self.mists = payload[at:at + mists * 40]
        at += mists * 40
        self.lines = written(LINE, payload, at, lines)
        at += lines * LINE.size
        self.prompts = written(PROMPT, payload, at, prompts)
        at += prompts * PROMPT.size
        self.rings = list(struct.iter_unpack("<4fI", payload[at:at + rings * 20]))
        at += rings * 20 + glows * 12
        self.counts = dict(prompts=prompts, rings=rings, glows=glows, lines=lines, mists=mists)
        size = self.width * self.height * 4 if self.flags & PICTURE else 0
        self.picture = payload[at:at + size]
        at += size
        last = []
        for flag, record in (GESTURES, GESTURE), (TRICONS, TRICON):
            count = 0
            if self.flags & flag:
                count, = struct.unpack_from("<I", payload, at)
                at += 4
            last.append([record.unpack_from(payload, at + i * record.size) for i in range(count)])
            at += count * record.size
        self.gestures, self.tricons = last
        self.shapes = []
        if self.flags & SHAPES:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            for _ in range(count):
                *shape, skins = SHAPE.unpack_from(payload, at)
                at += SHAPE.size
                changed = {}
                for _ in range(skins):
                    id, width, height = SKIN.unpack_from(payload, at)
                    at += SKIN.size
                    changed[id] = width, height, payload[at:at + width * height * 4]
                    at += width * height * 4
                self.shapes.append((*shape, changed))
        self.strands = []
        if self.flags & STRANDS:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            for _ in range(count):
                *strand, points = STRAND.unpack_from(payload, at)
                at += STRAND.size
                self.strands.append((*strand, list(POINT.iter_unpack(payload[at:at + points * POINT.size]))))
                at += points * POINT.size
        self.plates, self.labels = [], []
        if self.flags & OVERLAY:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.plates = list(PLATE.iter_unpack(payload[at:at + count * PLATE.size]))
            at += count * PLATE.size
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.labels = written(LABEL, payload, at, count)
            at += count * LABEL.size
        self.textures, self.quads, self.rain, self.gloom = [], [], [], 0.0
        if self.flags & EFFECTS:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.textures = [payload[at + i * 64:at + i * 64 + 64].split(b"\0")[0].decode("latin1") for i in range(count)]
            at += count * 64
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.quads = list(QUAD.iter_unpack(payload[at:at + count * QUAD.size]))
            at += count * QUAD.size
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.rain = list(RAIN.iter_unpack(payload[at:at + count * RAIN.size]))
            at += count * RAIN.size
            self.gloom, = struct.unpack_from("<f", payload, at)
            at += 4
        self.balloons = []
        if self.flags & BALLOONS:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.balloons = list(BALLOON.iter_unpack(payload[at:at + count * BALLOON.size]))
            at += count * BALLOON.size
        self.arenas = []
        if self.flags & ARENAS:
            count, = struct.unpack_from("<I", payload, at)
            at += 4
            self.arenas = list(ARENA.iter_unpack(payload[at:at + count * ARENA.size]))
            at += count * ARENA.size
        assert len(payload) == at, "payload size"


class Game:
    def __init__(self, args):
        ours, theirs = socket.socketpair()
        for end in ours, theirs:
            end.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4 << 20)
            end.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
        env = {k: v for k, v in os.environ.items() if not k.startswith("BW1_")}
        env.update(BW1_GAME_DIR=str(args.game_dir), BW1_REGISTRY_FILE=str(args.game_dir / "bw1-registry.txt"),
                   BW1_HEADLESS="1", BW1_BRIDGE_FD="0")
        if not args.audio:
            env["SDL_AUDIO_DRIVER"] = "dummy"
        env.update(pair.split("=", 1) for pair in args.env)
        self.log = open(args.log, "wb")
        self.process = subprocess.Popen([args.binary, "--game-dir", args.game_dir], stdin=theirs, env=env,
                                        cwd=args.game_dir, stdout=subprocess.DEVNULL, stderr=self.log)
        theirs.close()
        ours.settimeout(args.patience)
        self.socket = ours

    def read(self, size):
        data = bytearray(size)
        view = memoryview(data)
        while view:
            n = self.socket.recv_into(view)
            if not n:
                raise Closed
            view = view[n:]
        return bytes(data)

    def step(self, dt, flags=0, events=()):
        start = time.perf_counter()
        flags |= STEP_GESTURES | STEP_TRICONS | STEP_SHAPES | STEP_STRANDS | STEP_OVERLAY | STEP_EFFECTS | STEP_BALLOONS | \
            STEP_ARENAS
        packed = STEP.pack(STEP_MAGIC, flags, len(events), 0, dt) + b"".join(EVENT.pack(*e) for e in events)
        self.socket.sendall(packed)
        if flags & STEP_QUIT:
            return None
        header = self.read(PRESENT.size)
        counts = struct.unpack_from("<2I9I", header, 24)
        fixed = counts[3] * 84 + counts[4] * 4 + counts[6] * 40 + counts[7] * LINE.size + counts[8] * PROMPT.size + \
            counts[9] * 20 + counts[10] * 12
        payload = bytearray()
        for _ in range(counts[2]):
            head = self.read(8)
            payload += head + self.read(struct.unpack("<II", head)[1])
        entities = counts[3] * 84 + counts[4] * 4
        payload += self.read(entities)
        for _ in range(counts[5]):
            head = self.read(BONES.size)
            payload += head + self.read(BONES.unpack(head)[4] * 48)
        picture = counts[0] * counts[1] * 4 if struct.unpack_from("<I", header, 4)[0] & PICTURE else 0
        payload += self.read(fixed - entities + picture)
        for flag, record in (GESTURES, GESTURE), (TRICONS, TRICON):
            if struct.unpack_from("<I", header, 4)[0] & flag:
                count = self.read(4)
                payload += count + self.read(struct.unpack("<I", count)[0] * record.size)
        if struct.unpack_from("<I", header, 4)[0] & SHAPES:
            count = self.read(4)
            payload += count
            for _ in range(struct.unpack("<I", count)[0]):
                head = self.read(SHAPE.size)
                payload += head
                for _ in range(SHAPE.unpack(head)[4]):
                    head = self.read(SKIN.size)
                    _, width, height = SKIN.unpack(head)
                    payload += head + self.read(width * height * 4)
        if struct.unpack_from("<I", header, 4)[0] & STRANDS:
            count = self.read(4)
            payload += count
            for _ in range(struct.unpack("<I", count)[0]):
                head = self.read(STRAND.size)
                payload += head + self.read(STRAND.unpack(head)[5] * POINT.size)
        if struct.unpack_from("<I", header, 4)[0] & OVERLAY:
            for record in PLATE, LABEL:
                count = self.read(4)
                payload += count + self.read(struct.unpack("<I", count)[0] * record.size)
        if struct.unpack_from("<I", header, 4)[0] & EFFECTS:
            for size in 64, QUAD.size, RAIN.size:
                count = self.read(4)
                payload += count + self.read(struct.unpack("<I", count)[0] * size)
            payload += self.read(4)
        if struct.unpack_from("<I", header, 4)[0] & BALLOONS:
            count = self.read(4)
            payload += count + self.read(struct.unpack("<I", count)[0] * BALLOON.size)
        if struct.unpack_from("<I", header, 4)[0] & ARENAS:
            count = self.read(4)
            payload += count + self.read(struct.unpack("<I", count)[0] * ARENA.size)
        return Frame(header, bytes(payload), time.perf_counter() - start)


class Scene:
    """The retained entities, and everything about them that can be wrong."""

    def __init__(self):
        self.entities = {}
        self.aliases = {}
        self.shapes = {}  # By mesh key: the amounts and the skins.
        self.parts = set()
        self.eyes = {}
        self.eye_error = 0
        self.eye_samples = 0
        self.errors = collections.Counter()
        self.first = {}

    def fail(self, frame, kind, detail=""):
        self.errors[kind] += 1
        self.first.setdefault(kind, (frame.number, detail))

    def apply(self, frame):
        if frame.flags & RESET:
            self.entities.clear()
            self.parts.clear()
            self.eyes.clear()
            self.shapes.clear()
        self.aliases.update(frame.aliases)
        for key, *amounts, skins in frame.shapes:
            if not self.aliases.get(key, b"").startswith(b"CreatureMesh_"):
                self.fail(frame, "shape of a mesh that is not mixed", self.aliases.get(key))
            old = self.shapes.get(key, (None, {}))
            if old == (amounts, {**old[1], **skins}):
                self.fail(frame, "shape sent without a change", key)
            self.shapes[key] = amounts, {**old[1], **skins}
        ids = {e.id for e in frame.entities}
        if len(ids) != len(frame.entities):
            self.fail(frame, "an entity twice in a frame")
        for id in frame.removed:
            if self.entities.pop(id, None) is None:
                self.fail(frame, "unknown id removed", hex(id))
            if id in ids:
                self.fail(frame, "removed as well as sent", hex(id))
            self.eyes.pop(id, None)
        for e in frame.entities:
            if not e.id or HAND <= e.id:
                self.fail(frame, "reserved id", hex(e.id))
            if e.id in self.entities and self.entities[e.id].raw == e.raw:
                self.fail(frame, "sent without a change", hex(e.id))
            if e.mesh < 0 and e.mesh_key not in self.aliases:
                self.fail(frame, "mesh without an alias", hex(e.id))
            if not math.isfinite(sum(e.matrix)):
                self.fail(frame, "matrix not finite", hex(e.id))
            self.entities[e.id] = e
            if e.owner:
                self.parts.add(e.id)
        for id, (mesh, key, flags, matrices) in frame.bones.items():
            if self.aliases.get(key, b"").startswith(b"CreatureMesh_") and key not in self.shapes:
                self.fail(frame, "bones of a mixed mesh without its shape", hex(id))
            if not math.isfinite(sum(matrices)):
                self.fail(frame, "bones not finite", hex(id))
            if id >= HAND:
                continue
            e = self.entities.get(id)
            if e is None or not e.flags & POSED:
                self.fail(frame, "bones without a posed entity", hex(id))
            elif e.mesh_key != key:
                self.fail(frame, "bones of another mesh", hex(id))
        for id in list(self.parts):
            e = self.entities.get(id)
            if e is None:
                self.parts.discard(id)
            elif e.owner not in self.entities:
                self.fail(frame, "part without its owner", hex(id))
            elif e.flags & COLOUR:
                self.eye(frame, e)

    def eye(self, frame, e):
        """An eye turns and blinks, but its place in the space of the head's bone is always the same."""
        if e.owner not in frame.bones:
            return self.fail(frame, "eye without its body's bones", hex(e.id))
        bones = frame.bones[e.owner][3]
        # What is left of the bones that it has never moved from.
        known = self.eyes.get(e.id)
        places, best = {}, math.inf
        for i in known if known else range(len(bones) // 12):
            bone = bones[i * 12:i * 12 + 12]
            place = inside(bone, e.matrix[9:])
            if known:
                off = math.dist(place, known[i]) * math.hypot(*bone[:3])  # In metres of the world.
                best = min(best, off)
                if off > RIGID:
                    continue
                place = known[i]
            places[i] = place
        if known:
            self.eye_samples += 1
            self.eye_error = max(self.eye_error, best)
        if places:
            self.eyes[e.id] = places
        else:
            self.fail(frame, "eye not rigid to the head", f"{hex(e.id)} {best:.4f} m")
            self.eyes.pop(e.id)


def recording(path):
    if not path:
        return {}, 60
    data = json.loads(pathlib.Path(path).read_text())
    assert data["format"] == "bw1-frames-1"
    kinds = {
        "mouse_move": lambda e: (1, e["x"], e["y"], 0, 0),
        "mouse_rel": lambda e: (2, e["dx"], e["dy"], 0, 0),
        "mouse_button": lambda e: (3, e["button"], e["down"], 0, 0),
        "wheel": lambda e: (4, e["delta"], 0, 0, 0),
        "key": lambda e: (5, e["vk"], e["scan"], e["extended"], e["down"]),
        "focus": lambda e: (6, e["active"], 0, 0, 0),
    }
    return {i["after"]: [kinds[e["type"]](e) for e in i["events"]] for i in data["inputs"]}, data["refresh_hz"]


def spread(values, scale=1, unit=""):
    if not values:
        return "none"
    values = sorted(values)
    return " ".join(f"{name} {values[min(len(values) - 1, len(values) * q // 100)] * scale:.2f}{unit}"
                    for name, q in (("median", 50), ("p95", 95), ("p99", 99), ("max", 100)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=pathlib.Path, default=ROOT / "build-lockstep/blackandwhite")
    parser.add_argument("--game-dir", type=pathlib.Path, required=True, help="a copy: the game saves into it")
    parser.add_argument("--input", help="a bw1-frames-1 recording")
    parser.add_argument("--frames", type=int, default=1200)
    parser.add_argument("--rate", type=int, default=60, help="steps per second of game time")
    parser.add_argument("--picture", type=int, action="append", default=[], help="save this frame as a PNG")
    parser.add_argument("--always-draw", action="store_true", help="ask for the picture in every frame")
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("."), help="where the PNGs go")
    parser.add_argument("--log", default=os.devnull, help="what the game writes to stderr")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--audio", action="store_true", help="play the sound")
    parser.add_argument("--patience", type=float, default=60, help="seconds to wait for a frame")
    parser.add_argument("--end", choices=("quit", "close"), default="quit", help="how to stop the game")
    parser.add_argument("--trace", type=int, default=0, help="print a line every so many frames")
    args = parser.parse_args()
    args.game_dir, args.binary = args.game_dir.resolve(), args.binary.resolve()

    inputs, rate = recording(args.input)
    game, scene = Game(args), Scene()
    dt = 1 / args.rate
    frames, clock, late, status = [], None, 0, 0
    states = []
    try:
        for n in range(1, args.frames + 1):
            # The recording has its input after its frames, which are not as long as ours.
            first, last = round((n - 1) * rate / args.rate), round(n * rate / args.rate)
            events = [e for after in range(first, last) for e in inputs.get(after, ())]
            shoot = n in args.picture
            frame = game.step(dt, STEP_PICTURE if shoot or args.always_draw else 0, events)
            scene.apply(frame)
            if clock is not None:
                moved = frame.clock - clock
                if frame.seconds > GRACE:
                    late += 1
                if moved < dt - 1e-6 or (moved > dt + 1e-6 and frame.seconds < GRACE):
                    scene.fail(frame, "clock did not move by dt", f"{moved:.6f} in {frame.seconds:.3f} s")
            clock = frame.clock
            state = (frame.flags & (IN_GAME | PICTURE_ONLY), frame.land)
            if not states or states[-1][1] != state:
                states.append((n, state))
            if shoot:
                args.out.mkdir(parents=True, exist_ok=True)
                png(args.out / f"frame-{n:06}.png", frame.width, frame.height, frame.picture)
            if args.trace and n % args.trace == 0:
                print(f"{n:6} clock {frame.clock:9.3f} flags {frame.flags} entities {len(frame.entities):5}/"
                      f"{len(scene.entities):5} bones {frame.bones_count:4} {frame.bytes / 1024:7.1f} KB "
                      f"{frame.seconds * 1000:7.2f} ms cursor {frame.cursor} {frame.counts} {frame.lines[:1]}")
                if frame.quads:
                    used = collections.Counter(
                        (frame.textures[q[25]].split("\\")[-1] if q[25] < len(frame.textures) else "-", q[26])
                        for q in frame.quads)
                    print(f"       {len(frame.quads)} quads {dict(used)}")
                if frame.rain or frame.gloom:
                    print(f"       {len(frame.rain)} squares of rain, gloom {frame.gloom:.2f}")
            frames.append((frame.seconds, frame.flags & IN_GAME, len(frame.entities), len(scene.entities),
                           frame.bones_count, frame.bytes - len(frame.picture), len(frame.removed)))
    except (Closed, TimeoutError, ConnectionError) as error:
        print(f"the game stopped answering at frame {len(frames) + 1}: {type(error).__name__}")
        status = 1
    start = time.perf_counter()
    try:
        if args.end == "quit":
            game.step(0, STEP_QUIT)
    except OSError:
        pass
    game.socket.close()
    try:
        code = game.process.wait(40)
        print(f"the game exited with {code} after {time.perf_counter() - start:.1f} s")
        status |= code != 0
    except subprocess.TimeoutExpired:
        print("the game did not exit")
        game.process.send_signal(signal.SIGKILL)
        game.process.wait()
        status = 1

    playing = [f for f in frames if f[1]]
    print(f"{len(frames)} frames, {len(playing)} of them on a land, {late} longer than {GRACE * 1000:.0f} ms")
    if len(playing):
        steady = list(zip(*playing[len(playing) // 10:]))
        print("step        ", spread(steady[0], 1000, " ms"))
        print("sent        ", spread(steady[2]), "entities")
        print("retained    ", spread(steady[3]), "entities")
        print("poses       ", spread(steady[4]))
        print("frame       ", spread(steady[5], 1 / 1024, " KB"))
    print(f"eyes          {scene.eye_samples} samples, at most {scene.eye_error * 1000:.3f} mm from the head")
    for n, (flags, land) in states:
        print(f"from {n:6}   in game {bool(flags & IN_GAME)}, picture only {bool(flags & PICTURE_ONLY)}, {land!r}")
    for kind, count in scene.errors.most_common():
        print(f"WRONG {count:6}x {kind}, first in frame {scene.first[kind][0]}: {scene.first[kind][1]}")
    return status or bool(scene.errors)


if __name__ == "__main__":
    sys.exit(main())
