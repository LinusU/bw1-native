# Comparing Black & White by frame

See [Main campaign recordings](main_campaign.md) for the Land 1 session list,
how to continue the existing save and what to check on each build.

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
(`libavformat`, `libavcodec` and `libavutil`) before configuring
CMake. On macOS, `brew install pkgconf ffmpeg` provides these. For a private
FFmpeg build, set `-DCMAKE_PREFIX_PATH=/path/to/ffmpeg/prefix`. The decoder
and demuxer must support Bink. BW1 reads movies from the game's Data folder
and plays their music separately. A build without these libraries, or with
`-DBW1_MOVIES=OFF`, skips movies. Input intended for an intro can then land
on the profile dialog. Check the native log for `bink:` warnings.

## Record a new playthrough

Build Drydock with `cargo build --release -p drydock` from its checkout.
Check that `drydock run --help` includes `--record-frames`. From the root of
bw1-native, run

```sh
.venv/bin/python tools/frame_replay.py record
```

This opens the original Windows game in Drydock at 30 Hz. The default profile
is the persistent Drydock overlay in `local/runs/overlay`. Save normally in
the game. Use `record --fresh` for a separate, initially empty profile whose
new saves stay in the recording's `overlay-end`. Neither mode uses your native
profile. Quit the game or close the window and wait for the terminal to print
the saved path. A forced kill can prevent finalization.

### Play a campaign in short sessions

Use the **same command each time**, including the first session.

```sh
.venv/bin/python tools/frame_replay.py record --campaign main
```

The first launch starts with an empty Drydock profile. Create your player,
play for as long as you like, save in the game and quit. On later launches,
continue or load that save in the game. There is no automatic cutoff. Each
launch makes a new recording, even when you use the same in-game save slot.

The active saves live in `local/frame-campaigns/main/overlay`.
`local/frame-campaigns/main/recordings.txt` lists the completed recording IDs
in order. Each recording in `local/frame-recordings/<ID>` has a private
`overlay-start` for replay and `overlay-end` for resuming from that point.
You can replay any session independently, including one starting on Land 2.

If you already recorded the first session using `--fresh`, **instead of**
the first launch above, seed a new campaign from its ending save. Replace
`ID` with that recording's directory name, or use `latest` if it is the
most recent recording.

```sh
.venv/bin/python tools/frame_replay.py record --campaign main --resume ID
```

Omit `--resume` thereafter. Both `--fresh` and `--resume` refuse to overwrite
an existing named campaign. Use a different name to branch from an earlier
save, or `record --resume ID` to make just one separate recording. The older
timed conversions lack an ending save and cannot seed a campaign.

### Capture interval and comparison

The recorder takes a screenshot on the first presentation and every 1,800
presentations thereafter. Use `record --every 3600` for roughly two minutes
between captures at 30 fps. Set the display rate with `--refresh-hz`. Input
waits until the next guest presentation, which may take longer during loading.
Use the keyboard and mouse for these recordings. The recorder disables
automatic controller attachment.

```sh
.venv/bin/python tools/frame_replay.py compare latest
```

This runs the original and native builds headlessly on disposable copies of
the starting overlay. It selects the latest completed recording in
`local/frame-recordings` and creates a new report under `local/frame-comparisons`.
You can substitute an explicit recording folder for `latest`. Live recordings
use `build-frames/blackandwhite` if present, falling back to `build/blackandwhite`.
Use `--build PATH` to choose another native build. No extraction step is needed.

Open the printed `index.html`. The first two columns compare live captures with
the replay of the original. The tool checks exact RGB equality at the recorded
checkpoints and compares every presentation timestamp through the requested
limit. It reports the first clock mismatch separately. The remaining columns
show native and the absolute difference from the original replay. A nonzero
exit can indicate visual differences even when both runs reached the limit.
Adding `--every N` to the comparison adds checkpoints to the recorded set.
Only recorded checkpoints have a live image.

## Convert an older timed run

Use a fresh destination for each command.

```sh
run=20261217-101151
rec=local/frame-recordings/$run
.venv/bin/python tools/frame_replay.py extract "$run" "$rec"
.venv/bin/python tools/frame_replay.py compare "$rec" "local/frame-comparisons/$run" \
    --build build --every 1800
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
    --build build --every 1800 --reference "local/frame-comparisons/$run"
```

### Comparing simulation clocks

For live recordings, both `compare` and `repeat` use the recorded presentation
times by default. For converted runs, the default native clock uses the
nominal refresh rate. To include loading
pauses and movie pacing, add `--reference-clock` to `compare`. This runs
the original first, recording its virtual time at each presentation in
`original/present-ns.txt`. A comparison made with this tool also saves those
times in fixed-rate mode, so both modes can reuse the same original run.

```sh
.venv/bin/python tools/frame_replay.py compare "$rec" "local/clock-$run" \
    --build build --every 1800 --reference-clock \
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
0.1, with an average difference of at most 0.08 in each square of 16 by 16
pixels. The second limit finds something small that is missing, which hardly
changes the score of a whole picture. A differing pair, missing capture, early
exit or error gives a nonzero status. A game can exit normally a few frames early. Reaching the limit means
playback was stopped there. Neither outcome proves that gameplay matched
between checkpoints.

### Following the original exactly

The original reads the clock many times within a frame, and its threads move on meanwhile. Whether a sound
has ended or which random number a creature gets can depend on that, so the presentation times alone don't
keep native on the original's path for long. Add `--clock-reads` to also repeat those reads.

```sh
.venv/bin/python tools/frame_replay.py compare latest --clock-reads
```

This plays the original first. Drydock logs its clock reads to `original/clock-reads.bin`, along with the
points where its other threads matter (it needs a version whose `drydock run --help` has
`--log-clock-reads`). The native run then gets that log. Both games also write `state.txt`, with one line
per presentation for the game's two random seeds, its turn and the seed of the C runtime's `rand()`. One
random number too many, or one decision that turns out differently, changes these in every later frame. The
report names the first frame in which each of them differs, and the command fails if any does.

The pictures still differ slightly when these are all equal. The original draws with 16-bit colors and the
native renderer with 32-bit ones.

To test the rebuilt x86 executable, use `--rebuilt PATH/TO/runblack-linked.exe` instead of `--build`. Its
linker map has to lie beside it, as `runblack-linked.map`. It runs
in Drydock at a much higher speed and waits for the original's clock at each presentation and clock read, so
the speed of its code makes no difference. That also moves its main thread against the sound threads, which
changes a few random numbers. For a fair comparison, the original therefore plays a second time, held to its
own clock in the same way. With `--reference`, only what the earlier comparison lacks is played again.

## Checking native repeatability

Run two sequential native processes with separate profiles and logging. This
check uses only the extracted recording and native build.

```sh
.venv/bin/python tools/frame_replay.py repeat "$rec" "local/repeat-$run" \
    --build build --every 150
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

`frames.json` stores the format tag `drydock-frames-1` for live recordings
or `bw1-frames-1` for converted runs, `refresh_hz`, `double_clicks`,
the measured `frames` count and a sparse list of `inputs`. Each occupied slot
has one batch. For example, a click after presentation 17 can have this form.

```json
{"after":17,"events":[{"type":"mouse_move","x":276,"y":391},{"type":"mouse_button","button":0,"down":true}]}
```

Slot 0 precedes the first presentation. A capture of frame N is taken before
applying slot N to the next frame. Live recording starts with slot 1 and
stores its capture interval in `capture_every`. In converted recordings,
an event exactly on a boundary belongs to the following slot.
Inputs at or beyond the stop boundary have no following
frame to affect. Frames with no input retain the prior button and key state.

Each batch contains at most one final pointer position or accumulated relative
move, ordered button and key changes (including a press and release in the
same frame), and one summed wheel delta. Focus events are informational.
Live recording delivers the same batches during play and replay. Converting
old runs removes sub-frame paths after the fact and can change gameplay.

The native runner translates batches into a private `input.txt` stream for
`BW1_FRAME_REPLAY`. `BW1FRAMES1` uses the recorded refresh rate. For live
recordings or with `--reference-clock`, `BW1FRAMES2` includes one nanosecond timestamp per
presentation before the capture and input records. Repeated input polls
cannot replay a batch twice. The headless game keeps its own cursor and
ignores physical keyboard and pointer events. Setting, capturing or hiding
the virtual cursor leaves the desktop pointer alone. The renderer reads
back requested images before advancing the counter. At the limit the runner
stops without requesting a save.

In a native replay the clock advances with each presentation, and with
each clock read if those were recorded. The threads take turns on it. The
game's workers, the multimedia timers and the mixer each run at their
deadline, or once what they wait for is signalled, until their next blocking
call. This keeps speech completion and music markers on the same clock as
the scripts. The recording has no calendar date, so calendar reads start
at 2001-06-03 08:00 UTC, as in Drydock, and advance by the replay's clock.
Depth reads for sun visibility wait for the current frame. These controls
apply only to headless frame playback.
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
