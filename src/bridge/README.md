# The game's side of unreal-bw1

With `BW1_UNREAL_BRIDGE` the game can run without a window as the child of a renderer in
another process. The two take turns: the renderer sends a step with the time that has passed
and the input, the game computes one frame and sends what is on it. The layout of both
messages, and what each field means, is in [native_wire.h](native_wire.h). unreal-bw1 has the
same file as `game/native_wire.h`. The two must stay identical.

```sh
cmake -S . -B build-unreal -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBW1_DECOMP_DIR=/path/to/decomp -DBW1_UNREAL_BRIDGE=ON
cmake --build build-unreal --target bw1
```

Tested with the decomp at `4c4a891fe`. The bridge uses the game's own types, so a decomp that
renames them needs changes here. The option is off by default.

| File | |
| --- | --- |
| `bridge.cpp` | The connection, the clock, the input, closing. |
| `scene.cpp` | The objects of the land, poses, creatures. |
| `world.cpp` | The camera, the light, symbols, rings, arenas, hair and ropes. |
| `camera.cpp` | The camera of a frame, demonstrations with the hand, following the mouse. |
| `overlay.cpp` | What is written on the screen. |
| `effects.cpp` | The sprites and ribbons of the game's effects, and where its weather rains. |
| `extra.h` | What the build's copies of game sources call, see `bw1_hook` in CMakeLists.txt. |
| `check.cpp` | Compares what is sent with what is drawn, only with `BW1_BRIDGE_CHECK`. |

## Starting it

The game inherits a connected Unix stream. It saves when it closes, so tests need a copy of the
game's folder that can be thrown away.

| Variable | |
| --- | --- |
| `BW1_BRIDGE_FD` | The number of the stream. |
| `BW1_HEADLESS=1` | Required with it. |
| `BW1_BRIDGE_SCREEN=<width>x<height>` | The size of the game's screen, from 640x480, instead of the one in the player's settings. |
| `BW1_BRIDGE_DATE=<seconds>` | The Unix time at which the game starts. Dates follow the steps then, instead of being real. |
| `BW1_BRIDGE_GRACE=<seconds>` | How long a frame may take before the clock goes on, instead of 0.05. |
| `BW1_BRIDGE_EASING=1` | Ease the camera to the mouse and the wheel as the original does, instead of keeping the land under it. |
| `BW1_BRIDGE_DRAW=1` | Draw every frame, whether its picture is asked for or not. |

The same steps give the same game again with `BW1_BRIDGE_DATE` and a `BW1_BRIDGE_GRACE` that is
longer than the loading takes, up to the first script that waits for a sound to end. Sounds play
in real time.

## The clock

`GetTickCount` and `timeGetTime` move by `Step.dt` with each step and stand still within a frame.
A frame that takes longer than 50 ms, as when a land loads, goes on in real time from there, so
that nothing that waits can hang. The clock has moved by more than `dt` then. Other threads have
a clock that keeps running, at most 100 ms ahead while the game waits for a step.

Dates, `QueryPerformanceCounter`, `Sleep`, timers, the mixing of sound, and films stay in real
time. The game counts in whole milliseconds, as it always has.

When the original stops a sound it sleeps for 20 ms while the sound gets quieter. Here the mixer
computes those 20 ms at once, and the frame goes on.

## Input

`kEventMove` places the cursor. `kEventRelative` is the movement that DirectInput reports, which
turns and drags the camera, and leaves the cursor where it is. A mouse that moves needs both. All
events of a step reach the game before it computes the step's frame, and the thread that polls
the mouse in the original does not run.

Moving the cursor or the mouse shows in the frame of the same step. The wheel and the buttons
show in the next one, because the original reads them after it has drawn.

`cursor_sets` counts how often the game itself has placed the cursor. When it changes, the host
has to move its own to `cursor_x` and `cursor_y`.

## The scene

Everything on the land is sent, also what is out of view, because the renderer shows its shadows
and reflections. Each object remembers what was sent for it last. Collecting nearly 2000 of them
takes about 0.07 ms.

- What the game hides, such as an object that is unavailable, is removed. It comes back with the
  same id.
- A field is the exception: it is there also with nothing growing on it, with `cut` 0. It has
  `kEntityCrop`, and in `colour` what `Field::Draw` would tint it: green while it grows, white when
  ripe, darker while it burns.
- An entity with `kEntityOnLand` shows the footprint of its mesh on the land: trodden earth, paving,
  roots. Those that stand alone, such as the hollow for a stone that is missing, and the beds of
  brooks are `Footprint` records. They are sent in every frame.
- `kPresentReset` comes with another land or a loaded game. All entities are gone then, and their
  ids can mean something else.
- An entity with `kEntityPosed` is shown only in the frames that have bones for it. Those are the
  ones in which the game draws it, and for people and animals also those in which they are out of
  view within 200 m of the camera.
- Eyes and lids are parts: `owner` is the body. Both are taken after the game has drawn the frame.
- A held object is an ordinary entity that follows the hand. The hand has bones but no entity.
- Things in none of the game's lists, such as eyes, scrolls and signposts, are reported where the
  game draws them, by calls that the build puts into copies of its sources.
- Creatures and the hand are mixed from several files. Their alias is `CreatureMesh_` and the
  name of the base file. Compare it without regard to case.

Records that came later into the protocol are only sent to a host that asks for them, with a flag
in `Step.flags`. Hair, ropes and effects come only for what the game draws.

An effect is a list of `Quad`: every `LH3DSprite` that the game draws, and the triangles of its
ribbons, with the corners in the world, the file of the texture and whether it is added to the
picture. The sprites of the symbols at the hand are left out, as they come as `Tricon`.

### What is drawn but not sent

`check.cpp` finds these, and they are meant to be missing:

- The sky, the sun and its glow, for which there are fields, and the mist, which has records.
- The collar that turns above the leash's symbol. It belongs to the `Gesture`.
- The logo, which comes with `kPresentPictureOnly`.
- The beam of a scroll while its pulse is at 0. The original draws it with an alpha of 0 then.
- The hand, for a single frame when its state changes after it was drawn.

The shadow of a leash's rope on the land is left to the renderer. From reading the code, these
are missing too: the particles of miracles that are meshes, fragments of broken things, the net
of the fishermen, and the graphics of bookmarks.

## What is written on the screen

`overlay.cpp` gets it where the game draws it, so it is there exactly when the original shows it.
All places and sizes are in pixels of the game's screen. Shadows are left out: a text in pure
black counts as one.

- A `Line` is one row of a subtitle. A sentence that is too long takes several, which all start at
  the same left edge.
- A `Prompt` at the hand (`flags & 2`) has the top of its icon in `y`, and `x` is the place of the
  drawn hand before the prompt moves to one side. Others have their middle in `y`. With
  `flags & 0x10000` it is a key with its name in `text`, its right edge in `x` and its middle in
  `y`. What the key does is a `Label`.
- A `Plate` has one colour. Shading is sent as up to 32 plates next to each other.
- Plates and labels are for: the state of a creature, those in a fight, the pause, names and
  details of villagers, the text of signposts, how far a creature has learned something, the
  worth of a sacrifice, the texts of scripts.
- A `Balloon` is behind the text of a signpost or a creature, and the names and details of
  villagers. `gatheringtext.raw` has its corners and its tail, see `GatheringText::DrawBubble`.

The original hides names, details and rising numbers behind the land. These are missing:

- The pictures of gestures in a balloon.
- The glow under the word that is sung, and the one around a creature's bulb.
- The letters that turn around the hand.
- What only games in a network show: messages, the time limit, who is waiting.
- Output for debugging, and the editor's.

The timer of scripts is not among them, because version 1.20 never draws it.

## The game's own picture

Without `kStepPicture` nobody sees it. What draws into it waits, and is dropped by the next frame
unless something reads the picture first, as a saved game does. Textures are still uploaded, and
what the game draws into textures is still drawn. The depth is not read back either, so only the
land hides the sun, and its glow can take a moment to settle in the first pictures after a pause.

`kPresentPictureOnly` means that the frame has something that only the picture shows: loading
screens, logos and the front end, films, dialogs, the temple, the vision in a falling spell, and
the land behind a colour. The host should ask for pictures as long as it is set. The game draws
everything meanwhile.

## The size of the screen

`fov` is the angle across the picture. It does not depend on the size, so a wide screen shows less
above and below, not more at the sides. The angle down is
`2 * atan(tan(fov / 2) * height / width)`. The cursor is in pixels of this size.

- Dialogs are 800x600 pixels in the middle of any screen that is larger.
- The bars of a cutscene leave a picture of 16:9, so each is
  `(height - width * 9 / 16) / 2 * bars` high. On 16:9 there are none. Take 0 when it is negative.

## Closing

`kStepQuit` saves and closes as the original does. During a cutscene, where the original would
wait for its end, it closes without the automatic save, because the original never saves there.
The game also closes when the other end of the stream does. Before a profile exists it exits at
once. A game that hangs is ended after 20 seconds.

## Checking it

[tools/bridge_host.py](../../tools/bridge_host.py) plays a recording of input in lockstep, applies
the scene as a renderer would, and reports the times and everything that contradicts the protocol.

```sh
python3 tools/bridge_host.py --binary build-unreal/blackandwhite --game-dir /path/to/copy \
  --input recording.json --frames 1500 --picture 1400 --out /tmp/pictures
```

A build with `-DBW1_BRIDGE_CHECK=ON` also compares every mesh that the game draws with the
entities that the host has. It writes what is drawn but not sent, and what is in view but not
drawn, to the file in `BW1_BRIDGE_CHECK_REPORT`. Such a build is slow.
