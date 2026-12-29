# Black & White 1.20 · Main campaign recordings

We recorded the original Windows game in Drydock to test whether our rebuilt
x86 (`equivalent-units`) and native (`native-v2`) builds play the same way.
Each session starts from its own save snapshot, so a bug in one replay cannot
change the starting point of the next.

## Continue the campaign

From the root of `bw1-native`, use the same command every time.

```sh
.venv/bin/python tools/frame_replay.py record --campaign main
```

Load the latest save, play for roughly five minutes, save in-game and quit.
Wait for the terminal to print the recording ID. The next launch picks up
the same profile. Keep going through Land 1 and try to capture the transition
to Land 2. Leave off `--fresh` and `--resume` when continuing `main`.

## Land 1 · 26 December 2026

| Recording ID | Frames | What to look for |
|---|---:|---|
| `20261226-223206` | 7,758 | New profile, opening movie and arrival at the temple |
| `20261226-223734` | 10,164 | Village Store tutorial on supplying food and wood to builders |
| `20261226-224327` | 10,483 | Temple interior and rock-throwing tutorial |
| `20261226-224936` | 13,571 | Sculptor’s request for a rock to carve a Gate Stone |
| `20261226-225745` | 14,578 | Singing sailors asking for grain |

The ordered list in `local/frame-campaigns/main/recordings.txt` grows
automatically. Back up that campaign directory, including its active
`overlay/`, and `local/frame-recordings/` together. Git ignores both.
Each recording keeps `overlay-start/`, `overlay-end/`, frame-indexed input
in `frames.json`, presentation times in `present-ns.txt` and original screenshots
in `live/`. At 30 Hz we capture frame 1 and every 1,800 frames thereafter.

## Verify a build

```sh
id=$(tail -n 1 local/frame-campaigns/main/recordings.txt)
.venv/bin/python tools/frame_replay.py compare "local/frame-recordings/$id" "local/check-$id" \
    --build build --clock-reads
.venv/bin/python tools/frame_replay.py compare "local/frame-recordings/$id" "local/check-x86-$id" \
    --rebuilt ../bw1-decomp/build/BW1W120/runblack-linked.exe --reference "local/check-$id"
```

The first command tests the native build, the second the rebuilt x86 one with the same run of the original.
Use any ID above to revisit a specific mechanic. Open the printed `index.html`.

1. **Original control.** Check that every replay timestamp and every sampled RGB image match the live recording exactly. Investigate any mismatch here first.
2. **Game state.** Both builds should have the same random numbers and game turn as the original in every frame. If they don't, the command prints the first frame that differs. Look for the cause there, since everything after it follows from that difference.
3. **Pictures.** Inspect the camera, dialogue and game progress. Two pictures count as visually close with a normalized RGB error of 0.1 or less, and of 0.08 or less in the worst square of 16 pixels, which finds small things that are missing.

The creatures' hair always looks different in the native build. The game never sets where a strand starts, so the
original starts with whatever was in that memory. In these recordings that was a texture, whose bytes make positions
so large that most of the ape's tuft and the tiger's whiskers are never drawn. The native game gets zeroed memory,
where every strand falls into place. Pictures that show hair up close are therefore reported as different.

Fields of grain sway at an angle that each field takes from its own address in memory, which differs between all
three builds. `20261226-225745` at frame 5,400 is over the limit in the x86 build for that reason alone.
The light that a fire throws on the ground flickers from such an address too.

`20261226-223734` shows a key hint at frame 4,800. The recorded Drydock names the key "Right Ctrl", while Windows and
the native build say "Ctrl". A Drydock that names it correctly runs the original through different code, which moves
some presentation times by nanoseconds, so replay these recordings without that fix.

See the [frame replay guide](frame_replay.md) for setup, denser captures and repeatability checks.
