# Test maps

Twelve maps for recordings of game code that the campaign seldom reaches. `tools/make_test_maps.py` makes them
in `local/frame-campaigns/test-maps`, with the latest save of the main campaign. The main campaign and
the installed game stay as they are.

## Record a map

```sh
.venv/bin/python tools/frame_replay.py record --campaign test-maps
```

1. Click when the screen swirls, then choose **Start Skirmish Game**.
2. Pick a map and **Start Game**. The next screen has a list of things to try. Then **Go!**
3. Play for about five minutes.
4. Press Escape, then **Quit Black & White**. Wait for the recording ID.

Record one map at a time. A short recording is quick to replay, and a fault in one map does not hide the rest.
Alt+2 doubles the speed of time, Alt+1 halves it.

## The maps

The first three are worth the most.

| Map | What is there | What to try |
|---|---|---|
| 1 Miracles | A dispenser for each of the 34 miracles, a village, trees, animals | Tap a bubble to open its miracle, then cast it. Hold a bubble to carry it. Throw some, pour some, cast shields and hit them. |
| 5 War | A god that the computer plays, with a creature | Win once and lose once, in two recordings. |
| 2 Creatures | A rival creature, an arena, toys, totems | Leash, stroke, slap and feed yours. Show it miracles. Win one fight, lose one. |
| 3 Builders | Plans, a wonder, workshops, scaffolds | Join one to seven scaffolds and build. Make each kind of disciple. |
| 4 Nine tribes | Every tribe with all its buildings | Raise the totems and watch them worship. Cast from the worship sites. Break a wonder. |
| 6 Nature | Weather, animals, trees, fireflies, fish | Pick up one of everything. Burn, plant and water trees. Stay until night. |
| 7 Things | Rocks, toys, pots, pillars, single miracles | Pick up, shake and throw what you can, also at houses and into the sea. |
| 8 Football | Two villages with a pitch each | Watch a match until somebody scores. Take the ball, then a player. |
| 9 Land 2 to 5 | The campaign's lands without their story | Look around, take over a village. Scroll down the list for 3 to 5. |

In one of them, also go into the temple and visit each room, above all the statistics.

## Known differences

- **Fires.** `20261228-160126` at frame 7,200 is over the limit in the native build. The light of a fire flickers from
  an address in memory, which differs between all three builds.
- **Football.** Equal in all builds since 29 December, but not for certain. When a player waits for a pass, the game
  reads a height that it never set. The original happens to find a zero, left by `MobileWallHug::MoveTo`. Ours leaves
  one too since upstream's #2460, but that function does not match byte for byte yet. If the replay in the rebuilt x86
  game differs and a player runs off to a corner of the map, look there first.

## Change the maps

Edit `tools/make_test_maps.py` and run it again. It replaces the maps and keeps the save.

```sh
.venv/bin/python tools/make_test_maps.py
```

Lands 2 to 5 are made from the installed game's own files, so they are never in this repository.
