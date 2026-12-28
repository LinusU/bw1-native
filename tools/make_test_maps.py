#!/usr/bin/env python3
"""Little maps that reach game code the campaign seldom does, in a campaign folder that is ready to record.

    .venv/bin/python tools/make_test_maps.py                                  # make or update the maps
    .venv/bin/python tools/frame_replay.py record --campaign test-maps        # then Start Skirmish Game

They are ordinary skirmish maps, so the original, the x86 build and the native build all load them. They go
into the overlay of the campaign folder. The installed game stays as it is. Most stand on the plain of land 3,
about 500 by 180 metres of nearly level grass. See tools/test_maps.md for what to do in each.
"""
import argparse
import json
import math
import re

from drydock import GAME_DIR
from frame_replay import CAMPAIGNS, campaign_profile, saved_overlay

PLAYGROUNDS = "C:\\GAME\\SCRIPTS\\PLAYGROUNDS\\"
MTIME = 126360288000000000  # of files in an overlay, as Windows counts: the spring of 2001
LAND = r'.\DATA\LANDSCAPE\Land3.lnd'
TRIBES = "CELTIC AFRICAN AZTEC JAPANESE INDIAN EGYPTIAN GREEK NORSE TIBETAN".split()
MIRACLES = [
    "FIRE FIRE_PU1 FIRE_PU2 LIGHTNING_BOLT LIGHTNING_BOLT_PU1 LIGHTNING_BOLT_PU2 "
    "BEAM_EXPLOSION BEAM_EXPLOSION_PU1 BEAM_EXPLOSION_PU2 STORM STORM_PU1 STORM_PU2".split(),
    "HEAL HEAL_PU1 FOOD FOOD_PU1 WOOD WATER WATER_PU1 NATURE SHIELD PHYSICAL_SHIELD TELEPORT "
    "FLYING_FLOCK".split(),
    ["GROUND_FLOCK"] + ["CREATURE_SPELL_" + n for n in
     "FREEZE SMALL BIG WEAK STRONG INVISIBLE COMPASSION ANGRY ITCHY".split()],
]


class Map:
    def __init__(self, title, lines, camera, influence=1.0):
        self.lines = []
        self.towns = 0
        self.add("VERSION", 2.3)
        self.add("SET_LAND_NUMBER", 0)
        self.add("START_GAME_MESSAGE", title, 0)
        for line in lines:
            self.add("ADD_GAME_MESSAGE_LINE", line, 0)
        self.add("LOAD_LANDSCAPE", LAND)
        self.add("START_CAMERA_POS", camera)
        for kind in range(7):
            self.add("SET_GLOBAL_LAND_BALANCE", kind, 1.0)
        self.add("SET_TOWN_INFLUENCE_MULTIPLIER", influence)
        self.add("SET_PLAYER_INFLUENCE_MULTIPLIER", influence)

    def add(self, command, *args):
        def text(a):
            if isinstance(a, tuple):
                return f'"{a[0]:.2f},{a[1]:.2f}"'
            if isinstance(a, Word):
                return str(a)
            if isinstance(a, str):
                return f'"{a}"'
            return f"{a:.6f}" if isinstance(a, float) else str(a)
        self.lines.append(f"{command}({', '.join(map(text, args))})")

    def temple(self, x, z, player="PLAYER_ONE", angle=0, sites=()):
        self.add("CREATE_CITADEL", (x, z), 0, player, angle, 1000)
        for i, tribe in enumerate(sites):
            turn = 2 * math.pi * i / max(5, len(sites))
            at = (x + 43 * math.cos(turn), z + 43 * math.sin(turn))
            self.add("CREATE_WORSHIP_SITE", at, TRIBES.index(tribe), player, tribe, 0, 1000)

    def town(self, x, z, tribe, player="PLAYER_ONE", belief=1.0, people=12, homes="AABF", more=(), miracles=()):
        """A town around its centre, which can worship for these miracles; returns its number."""
        number, self.towns = self.towns, self.towns + 1
        self.add("CREATE_TOWN", number, (x, z), player, TRIBES.index(tribe), tribe)
        self.add("SET_TOWN_BELIEF", number, player, belief)
        self.add("SET_TOWN_BELIEF_CAP", number, player, 1.0)
        self.add("CREATE_TOWN_CENTRE", number, (x, z), f"{tribe}_ABODE_TOWN_CENTRE", 0, 1000, 0)
        for miracle in miracles:
            self.add("CREATE_NEW_TOWN_SPELL", number, miracle)
        ring = [(-24, -18), (0, -26), (24, -18), (-28, 6), (28, 6), (-14, 24), (14, 24), (-42, -8), (42, -8), (0, 44)]
        kinds = ["STORAGE_PIT", *more, *homes]
        for (dx, dz), kind in zip(ring, kinds):
            food = 3000 if kind == "STORAGE_PIT" else 0
            self.add("CREATE_ABODE", number, (x + dx, z + dz), f"{tribe}_ABODE_{kind}", 0, 1000, food, food)
        jobs = "HOUSEWIFE FORESTER FARMER HOUSEWIFE FISHERMAN SHEPHERD".split()
        for i in range(people):
            at = (x - 10 + 4 * (i % 6), z + 8 + 3 * (i // 6))
            self.add("CREATE_TOWN_VILLAGER", number, at, Word(f"{tribe}_{jobs[i % 6]}"), 18 + i)
        return number

    def dispenser(self, x, z, miracle, town=0, tribe="CELTIC", every=60.0):
        self.add("CREATE_SPELL_DISPENSER", town, (x, z), f"{tribe}_ABODE_SPELL_DISPENSER", miracle, 0.0, 1.0, every)

    def trees(self, x, z, kind, count, step=7):
        for i in range(count):
            at = (x + step * (i % 5) + (i // 5) % 2 * 3, z + step * (i // 5))
            self.add("CREATE_NEW_TREE", -1, at, kind, 1, i * 0.7, 1.0, 1.0)

    def herd(self, x, z, kind, count, flock, town=-1):
        self.add("CREATE_FLOCK", flock, (x, z), (x, z), 30, 10, town)
        for i in range(count):
            self.add("CREATE_NEW_ANIMAL", (x + 3 * (i % 4), z + 3 * (i // 4)), kind, flock, town, 14 + 2 * i)

    def thing(self, x, z, kind, angle=0.0, scale=1.0):
        self.add("CREATE_MOBILE_STATIC", (x, z), kind, 0.0, 0.0, angle, 0.0, scale)

    def stores(self, x, z):
        for i in range(6):
            self.add("CREATE_POT", (x + 6 * i, z), 8 if i % 2 else 7, 1, 500)

    def rival(self, player, creature, at):
        self.add("TOGGLE_COMPUTER_PLAYER", player, 1)
        self.add("SET_COMPUTER_PLAYER_CREATURE_LIKE", player, "PLAYER_ONE")
        self.add("CREATE_CREATURE_FROM_FILE", player, creature, "ComputerControlledCreature", at)

    def text(self):
        return ("\r\n".join(self.lines) + "\r\n").encode("latin1")


class Word(str):
    """An argument written without quotes."""



def miracles():
    m = Map("Miracles", [
        "Tap a bubble to open its miracle, then cast it. Each comes back after 6 seconds.",
        "Near row: fireballs, lightning, blasts, storms.",
        "Middle row: heal, food, wood, water, forest, shields, teleport, doves.",
        "Far row: wolves, then nine miracles for your creature.",
        "Closest to you: a village, trees and animals to cast on.",
        "Teleport works in pairs. Throw some, pour some.",
    ], (2375, 2268), influence=4.0)
    m.temple(2610, 2270, sites=["CELTIC"])
    m.town(2540, 2300, "CELTIC", people=18, homes="AABFE", miracles="FIRE HEAL FOOD WATER WOOD SHIELD".split())
    for r, row in enumerate(MIRACLES):
        for i, miracle in enumerate(row):
            m.dispenser(2270 + 18 * i, 2262 + 20 * r, miracle)
    m.town(2330, 2190, "NORSE", player="NEUTRAL", people=14, homes="AABCF")
    m.trees(2490, 2165, 5, 20)
    m.herd(2400, 2205, 8, 6, 1)
    m.herd(2430, 2205, 4, 8, 2)
    for i in range(6):
        m.thing(2440 + 7 * i, 2235, 16 + i)
    m.stores(2380, 2225)
    m.add("CREATE_NEW_TOWN_FIELD", 1, (2380, 2200), 0, 0.0)
    return m


def creatures():
    m = Map("Creatures", [
        "Your creature, a rival creature and an arena.",
        "Leash it, stroke it, slap it, feed it, throw it a ball.",
        "Let it eat grain, a cow and a villager. Let it drink and sleep.",
        "Show it a miracle until it can cast it.",
        "Then lead it to the rival creature and fight. Win one, lose one.",
    ], (2420, 2240), influence=4.0)
    m.temple(2600, 2260, sites=["JAPANESE"])
    m.town(2530, 2220, "JAPANESE", people=14, homes="AABD", more=["CRECHE"])
    m.temple(2230, 2300, "PLAYER_TWO")
    m.town(2250, 2200, "AZTEC", player="PLAYER_TWO", people=8, homes="AB",
           miracles="HEAL FOOD CREATURE_SPELL_BIG CREATURE_SPELL_WEAK".split())
    m.rival("PLAYER_TWO", 4, (2300, 2270))
    m.add("CREATE_ARENA", (2380, 2270), 30.0)
    for i, kind in enumerate([53, 54, 55, 56, 56, 56, 57, 49, 50, 51, 52]):
        m.thing(2410 + 7 * i, 2215, kind)
    for i, miracle in enumerate("HEAL FOOD WATER FIRE LIGHTNING_BOLT WOOD CREATURE_SPELL_BIG CREATURE_SPELL_SMALL "
                                "CREATURE_SPELL_STRONG CREATURE_SPELL_COMPASSION".split()):
        m.dispenser(2430 + 14 * i, 2310, miracle, tribe="JAPANESE")
    m.herd(2450, 2180, 8, 6, 1)
    m.herd(2480, 2180, 9, 4, 2)
    m.trees(2520, 2165, 0, 10)
    m.stores(2440, 2250)
    for i in range(4):
        m.add("CREATE_MOBILEOBJECT", (2450 + 6 * i, 2265), 17 + i % 3, 0, 1000)
    return m


def builders():
    m = Map("Builders", [
        "A town with plans, wood and workshops.",
        "Drop wood at the workshop. Take a scaffold from it.",
        "Join scaffolds, one to seven. See what each number can become, and build some.",
        "Damage a home with a rock. Drop a builder beside it.",
        "Make disciples: builder, forester, farmer, fisherman, breeder, trader, missionary.",
        "Raise the totem at the town centre and watch them worship.",
    ], (2400, 2230), influence=4.0)
    m.temple(2590, 2270, sites=["GREEK"])
    town = m.town(2430, 2250, "GREEK", people=30, homes="AABCD", more=["WORKSHOP", "CRECHE"])
    for i, kind in enumerate("WONDER GRAVEYARD A B C D E F".split()):
        at = (2330 + 28 * (i % 4), 2190 + 25 * (i // 4)) if i else (2330, 2280)
        m.add("CREATE_PLANNED_ABODE", town, at, f"GREEK_ABODE_{kind}", 0, 300 if kind == "WONDER" else 1000, 0, 0)
    m.add("CREATE_ABODE", town, (2500, 2300), "GREEK_ABODE_WORKSHOP", 0, 1000, 0, 3000)
    for i in range(9):
        m.add("CREATE_SCAFFOLD", town, (2470 + 9 * (i % 5), 2200 + 9 * (i // 5)), 0, 0, 1000)
    for i in range(8):
        m.add("CREATE_POT", (2380 + 7 * i, 2215), 7, 1, 2000)
    m.dispenser(2480, 2320, "WOOD", tribe="GREEK")
    m.dispenser(2495, 2320, "FOOD", tribe="GREEK")
    m.dispenser(2510, 2320, "FIRE", tribe="GREEK")
    m.trees(2540, 2170, 3, 25)
    m.add("CREATE_NEW_TOWN_FIELD", town, (2395, 2290), 0, 0.0)
    m.add("CREATE_NEW_TOWN_FIELD", town, (2395, 2310), 2, 0.0)
    m.town(2250, 2230, "INDIAN", player="NEUTRAL", people=10, homes="AAB")
    for i in range(6):
        m.thing(2560 + 6 * i, 2200, 16 + i)
    return m


def tribes():
    m = Map("Nine tribes", [
        "All nine tribes with their homes, wonders and graveyards.",
        "Seven are yours, two are not. Win those over.",
        "Set the totems so that every tribe comes to worship. Look at each dance.",
        "Cast miracles from the worship sites. Each tribe has its own five.",
        "Look into the buildings. Zoom in on people of each tribe.",
        "Break a wonder. Speed time up with Alt and 2, slow it with Alt and 1.",
    ], (2400, 2240), influence=4.0)
    m.temple(2660, 2250, sites=[t for t in TRIBES if t not in ("NORSE", "TIBETAN")])
    miracles = [miracle for row in MIRACLES for miracle in row]
    for i, tribe in enumerate(TRIBES):
        x, z = 2255 + 88 * (i % 5), 2175 + 110 * (i // 5)
        mine = tribe not in ("NORSE", "TIBETAN")
        m.town(x, z, tribe, player="PLAYER_ONE" if mine else "NEUTRAL", people=12, homes="ABCDEF",
               more=["WONDER", "GRAVEYARD"], miracles=miracles[i::7] if mine else ())
    return m


def war():
    m = Map("War", [
        "Another god is next door, with a creature.",
        "Win: take or destroy the town, then break the temple.",
        "Then play it once more and lose: break your own temple.",
        "No recording has reached either ending.",
    ], (2440, 2240), influence=2.0)
    m.temple(2620, 2260, sites=["NORSE"])
    m.town(2540, 2240, "NORSE", people=20, homes="AABF", miracles="FIRE HEAL SHIELD FOOD".split())
    m.temple(2240, 2290, "PLAYER_TWO", sites=["TIBETAN"])
    m.town(2290, 2200, "TIBETAN", player="PLAYER_TWO", people=16, homes="AAB",
           miracles="FIRE LIGHTNING_BOLT STORM HEAL SHIELD FOOD WOOD GROUND_FLOCK".split())
    m.rival("PLAYER_TWO", 2, (2270, 2260))
    m.town(2420, 2180, "EGYPTIAN", player="NEUTRAL", people=10, homes="AAB")
    for i, miracle in enumerate("FIRE_PU2 LIGHTNING_BOLT_PU2 BEAM_EXPLOSION BEAM_EXPLOSION_PU2 STORM_PU2 GROUND_FLOCK "
                                "SHIELD PHYSICAL_SHIELD HEAL_PU1 FOOD_PU1".split()):
        m.dispenser(2440 + 16 * i, 2310, miracle, tribe="NORSE")
    m.trees(2470, 2180, 12, 15)
    m.stores(2500, 2280)
    return m


def nature():
    m = Map("Nature", [
        "Every animal, bird and tree. Rain, snow, a storm and nightfall.",
        "Pick up one of each animal. Drop one from high up.",
        "Pull up trees, burn some, plant one, water one.",
        "Catch fireflies at night: hold them for a gift.",
        "Fly through each kind of weather. Shake things in the hand.",
    ], (2400, 2240), influence=4.0)
    m.temple(2650, 2270)
    town = m.town(2590, 2230, "INDIAN", people=18, homes="AABF")
    for i, (kind, rain, storm) in enumerate([(5, 1.0, 0), (4, 1.0, 0), (3, 0.5, 1), (1, 0.0, 0)]):
        m.add("CREATE_WEATHER_CLIMATE", i + 1, kind, (2230 + 110 * i, 2300), 60.0, 90.0)
        m.add("CREATE_WEATHER_CLIMATE_RAIN", i + 1, rain, 0, 0, 1 if rain else 0)
        m.add("CREATE_WEATHER_CLIMATE_TEMP", i + 1, -10.0 if kind == 4 else 20.0, -10.0 if kind == 4 else 20.0)
        m.add("CREATE_WEATHER_CLIMATE_WIND", i + 1, 20.0, 5.0, 5.0)
    m.lines.append('CREATE_WEATHER_STORM(3, "2450.00,2300.00", 600.0, 8, "60.00,76.00,10.00,460.00,1.00,1.10", '
                   '"0.12,500.00,0.50,2.00,0.50,2.00", "0,0,8,93,-3,39", 0.0, "2450.00,2300.00")')
    for i, kind in enumerate([0, 1, 2, 3, 4, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16]):  # the kinds the game can make
        m.herd(2290 + 30 * (i % 8), 2185 + 25 * (i // 8), kind, 3, 1 + i)
    for kind in range(23):
        m.add("CREATE_NEW_TREE", -1, (2230 + 12 * kind, 2240), kind, 1, 0.0, 1.0, 1.0)
    m.trees(2380, 2270, 3, 25)
    m.add("CREATE_NEW_BIG_FOREST", (2540, 2170), 0, 0, 0.0, 1.0)
    for i in range(12):
        m.add("CREATE_FIRE_FLY", (2300 + 9 * i, 2255 + 6 * (i % 3)))
    m.lines += ["FIRE_FLY_SPELL_REWARD_PROB(NONE, 0.0)", "FIRE_FLY_SPELL_REWARD_PROB(FIRE, 1.0)",
                "FIRE_FLY_SPELL_REWARD_PROB(HEAL, 1.0)", "FIRE_FLY_SPELL_REWARD_PROB(STORM, 1.0)"]
    m.add("CREATE_STREAM", 0)
    for i in range(6):
        m.add("CREATE_STREAM_POINT", 0, (2350 + 12 * i, 2160 - 12 * i))
    for i in range(4):
        m.add("CREATE_TOWN_FISH_FARM", town, (2745.0 + 10 * i, 2085.0), 0)
    m.add("CREATE_MIST", (2300, 2320), 0.0, 1398505633, 2.0, 1.0)
    m.dispenser(2540, 2290, "WATER")
    m.dispenser(2555, 2290, "NATURE")
    m.dispenser(2570, 2290, "FIRE")
    m.add("SET_NIGHTTIME", 300.0, 0.3, 0.2)
    return m


def things():
    m = Map("Things", [
        "Rocks, toys, pots, idols, pillars: one of each.",
        "Pick up what you can, shake it, throw it.",
        "Throw a rock at another, at a house, at a pillar, into the sea.",
        "Give food, wood and a toy to the village.",
        "Single miracles lie at the far side. Pick them up.",
    ], (2400, 2240), influence=4.0)
    m.temple(2650, 2270)
    m.town(2590, 2220, "EGYPTIAN", people=18, homes="AABC")
    skip = {4, 9, 10, 11, 12, 13, 15, 58}
    for i, kind in enumerate(k for k in range(61) if k not in skip):
        m.thing(2240 + 13 * (i % 22), 2165 + 14 * (i // 22), kind)
    for i, kind in enumerate([0, 1, 2, 3, 5, 6, 8, 9, 10, 11, 17, 18, 19]):
        m.add("CREATE_MOBILEOBJECT", (2240 + 13 * i, 2212), kind, 0, 1000)
    for kind in range(11):
        m.add("CREATE_POT", (2420 + 10 * kind, 2212), kind, 1, 300)
    features = ("Aztec Olmechead Feature,Aztec Statue Feature,Egyptian Needle Feature,Egyptian Well Feature,"
                "Fat Pilar Chalk,Pilar Lime,Pilar2 Sand,Pilar3 Volcanic,Spikey Pilar Lime,Prison Pillar 1,"
                "Tibetan Large Pillar Feature,Egyptian Pyramid Feature").split(",")
    for i, name in enumerate(features):
        m.add("CREATE_NEW_FEATURE", (2235 + 27 * i, 2240), name, 0, 500, 0)
    m.add("CREATE_ANIMATED_STATIC", (2560, 2300), "Norse Gate", 0, 1000)
    m.add("CREATE_ANIMATED_STATIC", (2520, 2300), "Piper Cave Entrance", 0, 1000)
    m.add("CREATE_BONFIRE", (2480, 2270), 24.7, 0.0, 1.0)
    for i in range(5):
        m.add("CREATE_STREET_LANTERN", (2490 + 12 * i, 2260), 59 if i % 2 else 7)
        m.add("CREATE_DEAD_TREE", (2500 + 10 * i, 2280), "PLAYER_ONE", i * 3, 1.0, 0.0, 0.0, 0.0)
    for r, row in enumerate(MIRACLES):
        for i, miracle in enumerate(row):
            m.add("CREATE_ONE_SHOT_SPELL_PU", (2240 + 14 * i, 2275 + 14 * r), miracle)
    return m


def football():
    m = Map("Football", [
        "Two villages with a pitch each. They play when nobody is at worship.",
        "Watch a whole match. Look for a goal and the wave of the crowd.",
        "Pick up the ball in a match, then throw it back. Pick up a player.",
        "Let your creature watch. Cast fire or rain on the second match.",
    ], (2345, 2270), influence=4.0)
    m.temple(2640, 2280)
    for x, tribe in ((2330, "CELTIC"), (2520, "AZTEC")):
        town = m.town(x, 2200, tribe, people=22, homes="CDECDECDE")
        m.add("CREATE_ABODE", town, (x + 10, 2285), f"{tribe}_ABODE_FOOTBALL_PITCH", 0, 1000, 0, 0)
        m.add("TOWN_DESIRE_BOOST", town, "Relaxation", 1.0)
    for i, miracle in enumerate(["FOOD", "WATER", "FIRE", "WOOD"]):
        m.dispenser(2410 + 14 * i, 2200, miracle)
    m.stores(2410, 2215)
    return m


MAPS = {"1 Miracles": miracles, "2 Creatures": creatures, "3 Builders": builders, "4 Nine tribes": tribes,
        "5 War": war, "6 Nature": nature, "7 Things": things, "8 Football": football}


def free_play(scripts, land):
    """A campaign land without its story. The temple that the story would build stands from the start."""
    text = (scripts / f"Land{land}.txt").read_bytes().decode("latin1")
    if not re.search(r'^CREATE_CITADEL\([^)]*"PLAYER_ONE"', text, re.M):
        text = re.sub(r'^CREATE_PLANNED_CITADEL\(\d+, ([^)]*"PLAYER_ONE"[^)]*\))', r"CREATE_CITADEL(\1", text,
                      count=1, flags=re.M)
    return text.encode("latin1")


def write(overlay, maps):
    """Put the maps in the overlay's playgrounds, in place of the game's own and of earlier ones."""
    manifest = overlay / "overlay.json"
    index = json.loads(manifest.read_text())
    for key in [k for k in index if k.startswith(PLAYGROUNDS)]:
        (overlay / "files" / key.encode().hex()).unlink(missing_ok=True)
        del index[key]
    for stock in (GAME_DIR / "Scripts/Playgrounds").glob("*.txt"):
        index[PLAYGROUNDS + stock.name.upper()] = "Deleted"
    (overlay / "files").mkdir(exist_ok=True)
    for name, data in maps.items():
        key = PLAYGROUNDS + name.upper()
        (overlay / "files" / key.encode().hex()).write_bytes(data)
        index[key] = {"File": {"name": name, "data": [], "attrs": 32, "mtime": MTIME}}
    manifest.write_text(json.dumps(index))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--campaign", default="test-maps", help="Campaign folder to make, or to update")
    p.add_argument("--profile", help="Recording whose ending save the new folder starts from "
                                     "(the latest one of the main campaign)")
    args = p.parse_args()
    maps = {f"{name}.txt": make().text() for name, make in MAPS.items()}
    maps.update({f"9 Land {land}.txt": free_play(GAME_DIR / "Scripts", land) for land in (2, 3, 4, 5)})
    resume = None
    if not (CAMPAIGNS / args.campaign / "overlay").exists():
        resume = args.profile or (CAMPAIGNS / "main/recordings.txt").read_text().split()[-1]
        saved_overlay(resume)
    elif args.profile:
        p.error(f"{args.campaign} already has a profile")
    with campaign_profile(args.campaign, False, resume) as (overlay, _):
        write(overlay, maps)
    print(f"{len(maps)} maps. Record with .venv/bin/python tools/frame_replay.py record --campaign {args.campaign}")


if __name__ == "__main__":
    main()
