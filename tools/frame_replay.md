# Comparing Black & White by frame

A frame is one presentation of the game image. The recording uses the original
game's presentation count, including loading screens. A game turn can span
many presentations.

## Running a comparison

Use Python 3.10+ with Pillow (`.venv/bin/python -m pip install Pillow`), a
native build containing the replay hooks, and a release build of Drydock with
`serve --stdio`. The defaults in [drydock.py](drydock.py) also apply here.
`DRYDOCK` selects the emulator and `BW1_GAME_DIR` selects the read-only install.
The reference executable is
`../bw1-decomp/orig/BW1W120/runblack-decrypted.exe`.

For movie playback, install `pkg-config` and FFmpeg development libraries
(`libavformat`, `libavcodec`, `libavutil` and `libswscale`) before configuring
CMake. On macOS, `brew install pkgconf ffmpeg` provides these. For a private
FFmpeg build, set `-DCMAKE_PREFIX_PATH=/path/to/ffmpeg/prefix`. The decoder
and demuxer must support Bink. BW1 reads movies from the game's Data folder
and plays their music separately. A build without these libraries, or with
`-DBW1_MOVIES=OFF`, skips movies. Input intended for an intro can then land
on the profile dialog. Check the native log for `bink:` warnings.

Run from the root of bw1-native. Use a fresh destination for each command.

```sh
run=20261217-101151
rec=local/frame-recordings/$run
.venv/bin/python tools/frame_replay.py extract "$run" "$rec"
.venv/bin/python tools/frame_replay.py compare "$rec" "local/frame-comparisons/$run" \
    --build build-frames --every 1800
```

Extraction plays the timed input once on the original and measures the virtual
time of every presentation. Loading pauses make multiplying seconds by the
nominal refresh rate inaccurate. Reuse an existing extracted folder by
skipping the first command.

Comparison runs both versions with the same extracted input. Open `index.html`
in the comparison directory for full-resolution pairs and absolute RGB
differences. `report.json` lists each frame, score, missing or unreadable
images, stop reasons and frame counts. See `native/result.json` and
`native/runner/runs/last.log` for native diagnostics.

* `--every 1800` takes one picture per 1,800 presentations, roughly one minute
  at 30 fps. Use 3,600 for two minutes at 30 fps or one minute at 60 fps.
* `--limit 600 --every 60` compares the first 600 frames at ten checkpoints.
  A run shorter than the interval gets a single capture at its limit.
  Otherwise only multiples of the interval are sampled. Both games continue
  through the requested limit or until they exit.
* `--timeout 1800` is the native wall-clock safety timeout in seconds.
* To test a different native build quickly, reuse an earlier comparison.
  The tool checks the recording, starting saves, original executable, frame
  limit and capture schedule before copying the reference pictures.

```sh
.venv/bin/python tools/frame_replay.py compare "$rec" "local/recheck-$run" \
    --build build-frames --every 1800 --reference "local/frame-comparisons/$run"
```

### Comparing simulation clocks

The default native clock uses the nominal refresh rate. To include loading
pauses and movie pacing, add `--reference-clock` to `compare`. This runs
the original first, recording its virtual time at each presentation in
`original/present-ns.txt`. A comparison made with this tool also saves those
times in fixed-rate mode, so both modes can reuse the same original run.

```sh
.venv/bin/python tools/frame_replay.py compare "$rec" "local/clock-$run" \
    --build build-frames --every 1800 --reference-clock \
    --reference "local/frame-comparisons/$run"
```

Omit `--reference` if an older comparison lacks timestamps. The file from
extraction describes the earlier timed input, whose presentation times may
change after input coalescing. It cannot replace this reference clock.
The native runner uses the timestamp of each completed frame for timers,
workers and the audio mixer. The Win32 tick counters follow Drydock's
initial uptime of 600 seconds and its 10 ms timer period. If the original
exits early, any remaining native frames advance at the nominal rate.
Both modes keep the exact same input and capture slots. A closer match
in game turns can still produce different camera paths or script decisions.

A score of zero means identical RGB pixels. The score is the root mean square
of all RGB channel differences divided by 255. Alpha is ignored. Images of
different dimensions are flagged without resizing. The command succeeds when
both games reach the requested limit and every requested pair scores at most
0.1. A differing pair, missing capture, early exit or error gives a nonzero
status. A game can exit normally a few frames early. Reaching the limit means
playback was stopped there. Neither outcome proves that gameplay matched
between checkpoints.

## Checking native repeatability

Run two sequential native processes with separate profiles and logging. This
check uses only the extracted recording and native build.

```sh
.venv/bin/python tools/frame_replay.py repeat "$rec" "local/repeat-$run" \
    --build build-frames --every 150
```

The command requires identical RGB pixels at every checkpoint, identical
script calls including their game turns and return values, and the same stop
reason and presentation count. It ignores the host elapsed-time column in
script logs. It fails on missing images, an entirely black capture set or a
failed run. Matching natural exits before the limit pass if all requested
images exist. Inspect the reported frame and script count. Two runs stuck
on the same menu can agree without entering gameplay. The separate `compare`
command checks fidelity against the original.

## Input and clock semantics

`frames.json` stores the format tag `bw1-frames-1`, `refresh_hz`, `double_clicks`,
the measured `frames` count and a sparse list of `inputs`. Each occupied slot
has one batch. For example, a click after presentation 17 can have this form.

```json
{"after":17,"events":[{"type":"mouse_move","x":276,"y":391},{"type":"mouse_button","button":0,"down":true}]}
```

Slot 0 precedes the first presentation. A capture of frame N is taken before
applying slot N to the next frame. An event exactly on a boundary belongs
to the following slot. Inputs at or beyond the stop boundary have no following
frame to affect. Frames with no input retain the prior button and key state.

Each batch contains at most one final pointer position or accumulated relative
move, ordered button and key changes (including a press and release in the
same frame), and one summed wheel delta. Focus events are informational.
Coalescing removes sub-frame paths and can change gameplay even on the
original. The frame-based original is the comparison reference.

The native runner translates batches into a private `input.txt` stream for
`BW1_FRAME_REPLAY`. `BW1FRAMES1` uses the recorded refresh rate. With
`--reference-clock`, `BW1FRAMES2` includes one nanosecond timestamp per
presentation before the capture and input records. Repeated input polls
cannot replay a batch twice. The headless game keeps its own cursor and
ignores physical keyboard and pointer events. Setting, capturing or hiding
the virtual cursor leaves the desktop pointer alone. The renderer reads
back requested images before advancing the counter. At the limit the runner
stops without requesting a save.

On each native replay presentation the software mixer renders the elapsed
samples, multimedia timers deliver due callbacks, and ready game workers
run in creation order until their next blocking call. This keeps speech
completion and music markers on the same clock as the scripts. The recording
has no calendar date, so calendar reads start at 2000-01-01 UTC and advance
by the frame clock. Depth reads for sun visibility wait for the current
frame. These controls apply only to headless frame playback.
The repeat check targets a single build, host and data set.

Only `frames.json` and `overlay-start/` are needed from the extracted recording
for playback. `present-ns.txt` is retained to audit extraction. Both runners
use disposable writable directories. The native runner clones or copies Data
and Scripts, creates a private Profiles tree, registry and logs, then applies
the recorded starting files. It imports the overlay's Drydock `registry.reg`
over native install defaults. An empty overlay starts without a profile,
even if the installation has one. The source recording and install stay untouched.

Run the fixture tests with
`.venv/bin/python -m unittest discover -s tools -p 'test_frame_replay.py'`.
