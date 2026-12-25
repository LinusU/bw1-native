# Native game backend for unreal-bw1

Build a separate macOS executable for Unreal from the bw1-native root.

```sh
cmake -S . -B build-unreal -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBW1_DECOMP_DIR="$PWD/work/frame-native" -DBW1_UNREAL_BRIDGE=ON
cmake --build build-unreal --target bw1
```

This was tested with the BW1W120 native decomp checkout at `3099a0766`.
Use a version that includes its villager heap membership fix for repeatable
playback. The bridge uses the game’s actual C++ types, so it needs no
addresses from the Windows executable. The option defaults to off.
When enabled, CMake instruments a copy of Camera.cpp in the build
directory at the last player-camera update
before projection and picking. Scripted and locked cameras retain control.

## Running

In the sibling unreal-bw1 checkout, follow **Running on bw1-native** in its
README. Build the Rust bridge in release mode and the Unreal project, then
start with `-game -BW1Config=/absolute/path/to/your/native.json`. Set
`native` to the absolute path of `build-unreal/blackandwhite`. The template
is `game/config.native.example.json` in that checkout.

Use a separate writable game copy for `native_dir`. The game can autosave
on exit. Use another disposable copy for tests, including the benchmark.
The `root` path points to the original installation for reading assets.
For a new player, leave `Profiles` empty and omit `bw1-registry.txt`. A
profile with existing saves needs its own matching registry.
Use the game's view for menus, press **Tab** to switch views and **Cmd+P**
to capture both views at one presentation. Add `-BW1NativeCamera` to
control the player camera from Unreal.

## Verifying the bridge

From the bw1-native root, with the other checkout next to it, compare the
two copies of the [wire layout](native_wire.h) and test the reader.

```sh
cmp src/bridge/native_wire.h ../unreal-bw1/game/native_wire.h
(cd ../unreal-bw1 && cargo test --release -p bw1-bridge)
```

From unreal-bw1, run the same input sequence twice with separate disposable
game directories initialized from the same save. Use input that reaches
gameplay in the warmup. Check the reported entity, pose and hand counts.

```sh
target/release/bw1 bench local/bench-world.json 8 --warmup 600 --inputs "$recording/frames.json"
target/release/bw1 bench local/bench-rgba.json 8 --warmup 600 --inputs "$recording/frames.json" --rgba
```

These measure the game and bridge without Unreal rendering. For full frame
times, launch Unreal with `-csvCaptureFrames=1200` and inspect the
`FrameTime` column of the CSV named in the Unreal log. Separate loading
and menu frames from gameplay.

## Frame flow

The Rust host gives the child a connected Unix stream via `BW1_BRIDGE_FD`.
One request carries input edges in order, optional camera data and a flag
for pixel capture. The game returns one snapshot at presentation and waits
for the next request. The connection is private to the two processes.
Mesh keys are local to the session. A loose mesh is identified by its
geometry signature on first use. Animation poses travel as world matrices.

Modern view skips the original colour readback. When requested, the GPU
copy overlaps snapshot collection. The host paces interactive play at
`refresh_hz`. The game still uses its live clock. For deterministic regression
tests use the [frame replay runner](../../tools/frame_replay.md) in a
separate process. The two input sources are mutually exclusive.
