"""Frame recording tests using a simulated Drydock connection and small RGB images."""
import json
from pathlib import Path
import struct
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from PIL import Image

import frame_replay as replay


class FrameReplayTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.run = self.root / "source"
        self.out = self.root / "output"
        self.out.mkdir()
        (self.run / "overlay-start").mkdir(parents=True)
        (self.run / "overlay-start" / "test").write_text("unchanged")

    def test_record_saves_starting_state_before_launch(self):
        overlay = self.run / "overlay-start"
        with patch.object(replay, "RECORDINGS", self.out), patch.object(replay, "OVERLAY", overlay), \
                patch.object(replay, "ROOT", self.root), patch.object(replay.subprocess, "Popen") as launch:
            def finish():
                cmd = launch.call_args.args[0]
                self.assertEqual(cmd[cmd.index("--exe") + 1], replay.ORIGINAL)
                self.assertEqual(cmd[cmd.index("--overlay") + 1], overlay)
                self.assertEqual(cmd[cmd.index("--record-frames") + 1], "60")
                folder = cmd[cmd.index("--artifacts") + 1]
                (overlay / "test").write_text("new save")
                data = dict(format="drydock-frames-1", capture_every=60, double_clicks=True,
                            frames=120, inputs=[], refresh_hz=30)
                (folder / "frames.json").write_text(json.dumps(data))
                return 0

            launch.return_value.__enter__.return_value.wait.side_effect = finish
            replay.record(SimpleNamespace(fresh=False, resume=None, campaign=None, every=60, refresh_hz=30))
            (self.out / "99999999-235959").mkdir()
            recording = replay.recording_folder(Path("latest"))
            self.assertEqual((recording / "overlay-start/test").read_text(), "unchanged")
            self.assertEqual((overlay / "test").read_text(), "new save")

    def test_campaign_continues_across_recordings_without_changing_old_saves(self):
        sessions = []
        recordings = self.root / "recordings"
        campaigns = self.root / "campaigns"

        def finish():
            cmd = launch.call_args.args[0]
            folder = cmd[cmd.index("--artifacts") + 1]
            overlay = cmd[cmd.index("--overlay") + 1]
            save = overlay / "save"
            sessions.append(save.read_text() if save.exists() else None)
            save.write_text(folder.name)
            (overlay / "overlay.json").write_text("{}")
            (folder / "frames.json").write_text(json.dumps(dict(
                format="drydock-frames-1", capture_every=60, double_clicks=True, frames=120, inputs=[], refresh_hz=30)))
            return 0

        def play(n, *options):
            argv = ["frame_replay.py", "record", *options]
            with patch("sys.argv", argv), patch.object(replay.time, "strftime", return_value=f"20261225-00000{n}"):
                replay.main()

        with patch.object(replay, "ROOT", self.root), patch.object(replay, "RECORDINGS", recordings), \
                patch.object(replay, "CAMPAIGNS", campaigns), patch.object(replay.subprocess, "Popen") as launch:
            launch.return_value.__enter__.return_value.wait.side_effect = finish
            play(1, "--campaign", "main")
            play(2, "--campaign", "main")
            play(3, "--fresh")
            play(4, "--campaign", "second", "--resume", "20261225-000003")
            play(5, "--resume", "20261225-000001")
            play(6, "--campaign", "main")
            for flag in (["--fresh"], ["--resume", "latest"]):
                with self.assertRaisesRegex(ValueError, "already exists"):
                    play(7, "--campaign", "main", *flag)
            with self.assertRaises(ValueError):
                play(7, "--campaign", "../escape")
            self.assertEqual(sessions, [None, "20261225-000001", None, "20261225-000003",
                                        "20261225-000001", "20261225-000002"])
            self.assertEqual((recordings / "20261225-000001/overlay-end/save").read_text(), "20261225-000001")
            self.assertEqual((recordings / "20261225-000002/overlay-start/save").read_text(), "20261225-000001")
            self.assertEqual((campaigns / "main/recordings.txt").read_text().splitlines(),
                             ["20261225-000001", "20261225-000002", "20261225-000006"])
            with (campaigns / "main/overlay/overlay.json").open() as manifest:
                self.assertEqual(json.load(manifest), {})
            (campaigns / "main/overlay/overlay.json").rename(self.root / "missing.json")
            with self.assertRaisesRegex(ValueError, "Missing save manifest"):
                play(7, "--campaign", "main")

    def test_live_validation_checks_unsampled_times_and_exact_rgb(self):
        (self.run / "live").mkdir()
        image = self.run / "live/00000001.png"
        Image.new("RGB", (2, 1)).save(image)
        for i, (clock, color, expected) in enumerate([
            ("1\n2\n", (0, 0, 0), True),
            ("1\n3\n", (0, 0, 0), False),
            ("1\n", (0, 0, 0), False),
            ("1\n2\n", (0, 0, 1), False),
            ("1\n2\n", None, False),
        ]):
            output = self.out / str(i)
            original = output / "original"
            original.mkdir(parents=True)
            (original / "present-ns.txt").write_text(clock)
            if color:
                Image.new("RGB", (2, 1), color).save(original / image.name)
            result = replay.live_reference(self.run, output, [1, 2], [1])
            self.assertEqual(result["verified"], expected)
            self.assertEqual(result["first_clock_difference"], None if clock == "1\n2\n" else 2)

    def test_compare_new_recording_uses_live_clock_and_profile(self):
        data = dict(format="drydock-frames-1", capture_every=3, double_clicks=True, frames=5,
                    inputs=[dict(after=2, events=[dict(type="wheel", delta=120)])], refresh_hz=30)
        (self.run / "frames.json").write_text(json.dumps(data))
        (self.run / "present-ns.txt").write_text("10\n20\n30\n40\n50\n")
        (self.run / "live").mkdir()
        (self.root / "blackandwhite").touch()
        out = self.out / "comparison"

        def capture(path):
            for frame in (1, 3):
                Image.new("RGB", (2, 1), (12, 45, 93)).save(path / f"{frame:08d}.png")

        capture(self.run / "live")

        def original(recording, folder, path, frames, limit, exe):
            self.assertEqual((recording, folder, frames, limit), (data, self.run, [1, 3], 4))
            (path / "present-ns.txt").write_text("10\n20\n30\n40\n")
            capture(path)
            return dict(frame=limit, stop="limit")

        def native(recording, folder, path, frames, limit, build, timeout, *, times):
            self.assertEqual((recording, folder, frames, limit), (data, self.run, [1, 3], 4))
            self.assertEqual(times, [10, 20, 30, 40])
            capture(path)
            return dict(frame=limit, stop="limit")

        argv = ["frame_replay.py", "compare", str(self.run), str(out), "--build", str(self.root), "--limit", "4"]
        with patch("sys.argv", argv), patch.object(replay, "original", original), \
                patch.object(replay, "native", native), patch.object(replay, "reference_id", return_value="id"):
            self.assertEqual(replay.main(), 0)
        report = json.loads((out / "report.json").read_text())
        self.assertEqual(report["clock"], "recorded")
        self.assertTrue(report["live"]["verified"])

    def test_equal_boundary_and_same_frame_tap(self):
        down = dict(type="key", vk=65, scan=30, extended=False, down=True)
        up = dict(down, down=False)
        motion = dict(type="mouse_move", x=1, y=2)
        click = dict(type="mouse_button", down=True, button=0)
        events = [(11, up), (9, motion), (10, down), (12, click), (12, dict(click, down=False))]
        data = dict(input_timeline=[dict(at_ns=t, ev=e) for t, e in events])
        (self.run / "provenance.json").write_text(json.dumps(data))
        (self.out / "present-ns.txt").write_text("10\n20\n30\n")
        replay.convert(self.run, self.out)
        recording = replay.load_recording(self.out)
        self.assertEqual(recording["inputs"], [
            dict(after=0, events=[motion]),
            dict(after=1, events=[down, up, click, dict(click, down=False)]),
        ])
        self.assertFalse(recording["double_clicks"])
        self.assertEqual(recording["refresh_hz"], 60)
        self.assertEqual((self.out / "overlay-start" / "test").read_text(), "unchanged")
        script = self.out / "input.txt"
        replay.native_script(recording, [2], 3, script)
        self.assertEqual(script.read_text().splitlines(), [
            "BW1FRAMES1 3 60 0", "2 capture 0 0 0 0", "0 move 1 2 0 0",
            "1 key 65 30 0 1", "1 key 65 30 0 0", "1 button 0 1 0 0", "1 button 0 0 0 0",
        ])
        recording["inputs"].append(recording["inputs"][-1])
        (self.out / "frames.json").write_text(json.dumps(recording))
        with self.assertRaises(ValueError):
            replay.load_recording(self.out)

    def test_motion_and_wheel(self):
        move = dict(type="mouse_move", x=5, y=9)
        rel = dict(type="mouse_rel", dx=2, dy=-1)
        wheel = dict(type="wheel", delta=120)
        self.assertEqual(replay.batch([move, wheel, rel, move, rel, wheel]),
                         [dict(move, x=7, y=8), dict(wheel, delta=240)])
        self.assertEqual(replay.batch([rel, rel]), [dict(rel, dx=4, dy=-2)])
        self.assertEqual(replay.batch([wheel, dict(wheel, delta=-120)]), [])
        with self.assertRaises(ValueError):
            replay.batch([dict(type="unsupported")])

    def test_capture_schedule(self):
        self.assertEqual(replay.capture_frames(6218, 1800), [1800, 3600, 5400])
        self.assertEqual(replay.capture_frames(30, 1800), [30])
        self.assertEqual(replay.capture_frames(60, 30), [30, 60])
        with self.assertRaises(ValueError):
            replay.capture_frames(100, 0)

    def test_original_orders_input_after_screenshot(self):
        events = [dict(type="wheel", delta=120)]
        seen = []

        def call(method, **params):
            seen.append(method)
            if method == "run":
                number = seen.count("run")
                if number == 3:
                    return {"stop": {"Exited": {"code": 0}}}
                return {"stop": {"Presented": {}}, "frames_presented": number, "virtual_s": number / 30}
            if method == "input":
                self.assertEqual(params["events"], events)

        recording = dict(inputs=[dict(after=n, events=events) for n in (0, 2)],
                         double_clicks=True, refresh_hz=30)
        with patch.object(replay, "session") as session:
            session.return_value.__enter__.return_value = call
            stop = replay.original(recording, self.run, self.out, [2], 4, replay.ORIGINAL)
        self.assertEqual(stop, dict(frame=2, stop="exit"))
        self.assertEqual(seen, ["input", "run", "run", "screenshot", "input", "run"])
        settings = json.loads((self.out / "settings.json").read_text())
        self.assertEqual(settings, dict(events=[], double_clicks=True))
        self.assertEqual((self.out / "present-ns.txt").read_text().splitlines(), ["33333333", "66666667"])

    def test_held_game_follows_an_earlier_clock(self):
        recording = dict(inputs=[], double_clicks=True, refresh_hz=30)

        def call(method, **params):
            if self.frame == 2:
                raise RuntimeError("int3 at 0x401000")
            self.frame += 1
            return {"stop": {"Presented": {}}, "frames_presented": self.frame, "virtual_s": self.frame / 30}

        self.frame = 0
        with patch.object(replay, "session") as session, patch.object(replay, "original_state", return_value=(1, 2, 3, 4)) as state:
            session.return_value.__enter__.return_value = call
            session.return_value.__exit__.return_value = False
            (self.root / "ours.map").write_text(
                " 0003:0033b97c       ?g_game@GGame@@2PAV1@A     0000000000d0197c     Game.equivalent.o\n"
                " 0003:0026a054       ___tlsindex                0000000000c30054     tidtable.obj\n")
            stop = replay.held(recording, self.run, self.out, [], 4, self.root / "ours.exe", Path("reference"))
        self.assertEqual(stop, dict(frame=None, stop="error", detail="int3 at 0x401000"))
        self.assertEqual((self.out / "state.txt").read_text(), "1 1 2 3 4\n2 1 2 3 4\n")
        self.assertEqual(state.call_args.args, (call, 0xD0197C, 0xC30054))
        options = session.call_args.kwargs
        self.assertEqual(options["clock_reads"], "reference/clock-reads.bin")
        self.assertEqual(options["present_times"], "reference/present-ns.txt")
        self.assertNotIn("log_clock_reads", options)

    def test_rebuilt_game_is_compared_with_the_original_held_alike(self):
        played = []

        def play(recording, folder, out, captures, limit, exe, *options):
            played.append((out.name, exe, *options))
            return dict(frame=limit, stop="limit")

        previous = self.root / "previous"
        exe = Path("ours.exe")
        with patch.object(replay, "original", play), patch.object(replay, "held", play):
            stops = replay.compare_x86({}, self.run, self.out, [], 4, exe, None, "id")
            free = self.out / "free"
            self.assertEqual(played[0], ("free", replay.ORIGINAL, True))
            self.assertEqual(sorted(played[1:]), [("original", replay.ORIGINAL, free), ("rebuilt", exe, free)])
            self.assertEqual(set(stops), {"free", "original", "rebuilt"})
            for runs, again in ((["original", "native"], ["original", "rebuilt"]), (list(stops), ["rebuilt"])):
                played.clear()
                (self.out / "free").rmdir()
                previous.mkdir(exist_ok=True)
                stop = dict(frame=4, stop="limit")
                report = dict(reference_id="id", runs={side: stop for side in runs})
                (previous / "report.json").write_text(json.dumps(report))
                stops = replay.compare_x86({}, self.run, self.out, [], 4, exe, previous, "id")
                self.assertEqual(sorted(name for name, *_ in played), again)
                self.assertEqual(set(stops), {"free", "original", "rebuilt"})

    def test_reference_clock_preserves_input_slots(self):
        path = self.out / "present-ns.txt"
        path.write_text("190000000\n190000001\n1730000000\n")
        times = replay.reference_clock(path, dict(frame=3, stop="exit"), 4, 30)
        self.assertEqual(times, [190000000, 190000001, 1730000000, 1763333333])
        recording = dict(inputs=[dict(after=2, events=[dict(type="wheel", delta=120)])],
                         double_clicks=False, refresh_hz=30)
        fixed, timed = self.out / "fixed", self.out / "timed"
        replay.native_script(recording, [2], 4, fixed)
        replay.native_script(recording, [2], 4, timed, times)
        lines = timed.read_text().splitlines()
        self.assertEqual(lines[0], "BW1FRAMES2 4 30 0")
        self.assertEqual(lines[1:5], list(map(str, times)))
        self.assertEqual(lines[5:], fixed.read_text().splitlines()[1:])

    def test_invalid_reference_clock(self):
        path = self.out / "present-ns.txt"
        for data in (None, "", "1", "1\n0", "-1\n0", "0\n30000000001", "1\nxyz"):
            if data is not None:
                path.write_text(data)
            with self.subTest(data=data), self.assertRaises(ValueError):
                replay.reference_clock(path, dict(frame=2, stop="limit"), 2, 30)

    def test_comparison(self):
        for name in ("original", "native", "diff"):
            (self.out / name).mkdir()
        a = self.out / "original/00000001.png"
        b = self.out / "native/00000001.png"
        Image.new("RGB", (2, 1)).save(a)
        self.assertEqual(replay.compare_pair(self.out, 1)["missing"], ["native"])
        b.write_bytes(b"invalid")
        self.assertEqual(replay.compare_pair(self.out, 1)["status"], "unreadable")
        Image.new("RGB", (1, 1)).save(b)
        self.assertEqual(replay.compare_pair(self.out, 1)["status"], "size mismatch")
        Image.new("RGB", (2, 1), (255, 0, 0)).save(b)
        row = replay.compare_pair(self.out, 1)
        self.assertAlmostEqual(row["rmse"], (1 / 3) ** 0.5)
        self.assertEqual(row["status"], "different")
        black = Image.new("RGB", (640, 480))
        black.save(a)
        black.paste((60, 0, 0), (320, 160, 336, 176))
        black.save(b)
        row = replay.compare_pair(self.out, 1)
        self.assertLess(row["rmse"], 0.01)
        self.assertAlmostEqual(row["block"], 60 / 255)
        self.assertEqual(row["status"], "different")
        Image.new("RGB", (2, 1)).save(a)
        Image.new("RGB", (2, 1)).save(b)
        stops = dict(original=dict(frame=2, stop="limit"), native=dict(frame=1, stop="exit"))
        self.assertFalse(replay.report(self.out, [1], 2, stops, "id"))
        stops["native"] = stops["original"]
        self.assertTrue(replay.report(self.out, [1], 2, stops, "id"))
        self.assertFalse(replay.report(self.out, [1, 2], 2, stops, "id"))

    def test_states_find_the_first_difference(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            for side, seed in (("original", 7), ("native", 8)):
                (out / side).mkdir()
                (out / side / "state.txt").write_text(f"1 0 0 0 1\n2 5 {seed} 1 1\n3 {seed} {seed} 2 1\n")
            first = {"random seed": 3, "local random seed": 2, "game turn": None, "rand() seed": None}
            self.assertEqual(replay.compare_states(out), dict(frames=3, first_difference=first))
            (out / "native/state.txt").write_text("1 0 0 0 1\n2 5 7 1 1\n")
            self.assertEqual(replay.compare_states(out), dict(frames=2, first_difference=dict.fromkeys(first)))
            (out / "native/state.txt").write_text("1 0 0 0 1\n3 7 7 2 1\n")
            with self.assertRaisesRegex(ValueError, "native replay skipped frames"):
                replay.compare_states(out)

    def test_report_requires_equal_states_in_every_frame(self):
        for side in ("original", "native"):
            (self.out / side).mkdir()
            Image.new("RGB", (2, 2)).save(self.out / side / "00000001.png")
        stops = {side: dict(frame=2, stop="limit") for side in ("original", "native")}
        for frames, first, passes in ((2, None, True), (1, None, False), (2, 2, False)):
            states = dict(frames=frames, first_difference={"game turn": first})
            self.assertEqual(replay.report(self.out, [1], 2, stops, "id", states=states), passes)

    def test_original_state_follows_the_threads_runtime_data(self):
        memory = {replay.GAME: struct.pack("<I", 0x5000000), 0x5000000 + replay.GAME_STATE: struct.pack("<3I", 1, 2, 3),
                  replay.RUNTIME_DATA_INDEX: struct.pack("<I", 4),
                  0x7000 + replay.THREAD_LOCAL_STORAGE + 16: struct.pack("<I", 0x9000), 0x9014: struct.pack("<I", 6)}

        def call(method, **params):
            if method == "regs.get":
                return dict(regs=dict(fs_base=0x7000))
            self.assertEqual(len(memory[params["addr"]]), params["len"])
            return dict(hex=memory[params["addr"]].hex())

        self.assertEqual(replay.original_state(call), (1, 2, 3, 6))

    def test_reference_identity(self):
        (self.run / "frames.json").write_text("{}")
        exe = self.root / "exe"
        exe.write_bytes(b"test")

        def identity(interval=2):
            return replay.reference_id(self.run, [interval], 4, exe)

        expected = identity()
        self.assertNotEqual(expected, identity(3))
        (self.run / "overlay-start/test").write_text("different")
        self.assertNotEqual(expected, identity())
        (self.run / "original").mkdir()
        (self.run / "original/00000002.png").write_bytes(b"example")
        (self.run / "original/present-ns.txt").write_text("1\n2\n3\n4\n")
        stop = dict(frame=4, stop="limit")
        (self.run / "report.json").write_text(json.dumps(dict(reference_id=expected, runs=dict(original=stop))))
        with self.assertRaises(ValueError):
            replay.reuse_original(self.run, self.out, [2], identity())
        self.assertEqual(replay.reuse_original(self.run, self.out, [2], expected), stop)
        self.assertEqual((self.out / "00000002.png").read_bytes(), b"example")
        self.assertEqual((self.out / "present-ns.txt").read_text(), "1\n2\n3\n4\n")

    def test_scratch_is_private(self):
        install = self.root / "game"
        for name in ("Data", "Scripts", "Profiles"):
            (install / name).mkdir(parents=True)
        (install / "Profiles/save").write_text("real")
        (install / "bw1-registry.txt").write_text("registry")
        overlay = self.run / "overlay-start"
        key = "C:\\GAME\\PROFILES\\SAVE"
        index = {"C:\\GAME\\PROFILES": {"Dir": {"name": "Profiles"}}, key: {"File": {"name": "save"}}}
        (overlay / "overlay.json").write_text(json.dumps(index))
        (overlay / "files").mkdir()
        save = overlay / "files" / key.encode().hex()
        save.write_text("recorded")
        with patch.object(replay, "GAME_DIR", install):
            game = self.out / "game"
            replay.scratch(game, overlay)
            self.assertEqual((game / "Profiles/save").read_text(), "recorded")
            # The first recording of a campaign has no registry, and the original shows version 1.00 then.
            version = b"GameVersion".hex() + " 4 64000000\n"
            self.assertTrue((game / "bw1-registry.txt").read_text().endswith(version))
            (game / "Profiles/save").write_text("updated")
            (game / "bw1-registry.txt").write_text("updated")
            self.assertEqual(save.read_text(), "recorded")
            self.assertEqual((install / "Profiles/save").read_text(), "real")
            self.assertEqual((install / "bw1-registry.txt").read_text(), "registry")
            link = self.root / "alias"
            link.symlink_to(install, target_is_directory=True)
            for unsafe in (link / "new", self.run / "new", self.out):
                with self.assertRaises((ValueError, FileExistsError)):
                    replay.new_folder(unsafe, self.run)
            index[key]["File"]["name"] = "../outside"
            (overlay / "overlay.json").write_text(json.dumps(index))
            with self.assertRaises(ValueError):
                replay.scratch(self.out / "unsafe", overlay)

    def test_import_recorded_registry(self):
        overlay = self.run / "overlay-start"
        registry = overlay / "registry.reg"
        registry.write_text(r'''REGEDIT4
[HKEY_CURRENT_USER\Profile]
"Name"=hex:41,00,00,00
"Count"=dword:12345678
"Text"="a\\b"
"GameDir"="C:\\GAME"
[HKEY_LOCAL_MACHINE\Setup]
@=hex(1):e9,00
''')
        game = "536f6674776172655c4c696f6e686561642053747564696f73204c74645c426c61636b2026205768697465"
        self.assertEqual(replay.native_registry(overlay).splitlines(), [
            f"value CU {game} 47616d6556657273696f6e 4 64000000",
            "key CU 50726f66696c65",
            "value CU 50726f66696c65 4e616d65 3 41000000",
            "value CU 50726f66696c65 436f756e74 4 78563412",
            "value CU 50726f66696c65 54657874 1 615c6200",
            "key LM 5365747570",
            "value LM 5365747570 - 1 e900",
        ])
        registry.write_text("REGEDIT4\n[HKEY_CURRENT_USER\\Profile]\n@=hex:zz")
        with self.assertRaises(ValueError):
            replay.native_registry(overlay)

    def test_exact_native_repeat(self):
        stops = [dict(stop="exit", frame=6)] * 2
        args = (self.run, self.out, [5], stops)
        for i, folder in enumerate((self.run, self.out)):
            (folder / "runner/runs").mkdir(parents=True)
            log = folder / "runner/runs/last.log"
            log.write_text(f"[script] {i}.20 #4 t2 TEXT_READ( ) -> 1\n")
            Image.new("RGB", (4, 4), "red").save(folder / "00000005.png")
        self.assertEqual(replay.check_repeat(*args), 1)
        with self.assertRaisesRegex(ValueError, "same frame"):
            replay.check_repeat(*args[:-1], [stops[0], dict(stop="exit", frame=7)])
        with self.assertRaisesRegex(ValueError, "same frame"):
            replay.check_repeat(*args[:-1], [dict(stop="error", frame=None)] * 2)
        log.write_text("[script] 1.20 #4 t2 TEXT_READ( ) -> 0\n")
        with self.assertRaisesRegex(ValueError, "script call #1"):
            replay.check_repeat(*args)
        log.write_text("")
        with self.assertRaisesRegex(ValueError, "script call #1"):
            replay.check_repeat(*args)
        image = Image.new("RGB", (4, 4), "red")
        image.putpixel((1, 2), (254, 0, 0))
        image.save(self.out / "00000005.png")
        with self.assertRaisesRegex(ValueError, "frame 5"):
            replay.check_repeat(*args)
        for folder in (self.run, self.out):
            Image.new("RGB", (4, 4)).save(folder / "00000005.png")
        with self.assertRaisesRegex(ValueError, "black"):
            replay.check_repeat(*args)
