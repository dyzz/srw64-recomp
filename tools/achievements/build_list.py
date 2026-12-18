"""Builds the Recomp Achievements memory list for Marchwind64 (srw64-recomp), docs/design/achievements.md.

RecompLauncher hosts the list: paste tools/achievements/srw64-recomp.json into the developer hub
(PC recomps, Achievements) after changing a rule here and running this again.

Addresses are RDRAM offsets (KSEG0 minus 0x80000000). N64 values are big-endian:
0xH = 8-bit, 0xI = 16-bit BE, 0xM..0xT = bits 0..7 of a byte.
Usage: python tools/achievements/build_list.py [out.json]
       python tools/achievements/build_list.py --reference out.json   (the rules roster_event replaces)
"""
import glob
import json
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[2]
args = [a for a in sys.argv[1:] if a != "--reference"]
reference = len(args) < len(sys.argv) - 1
out = Path(args[0]) if args else root / "tools/achievements/srw64-recomp.json"

MODE = 0x15DA02          # game mode (u8): 0x24 after a stage clear (3D4A), 7 title, 0x1C title demo, 0x1A karaoke
CLEARED = 0x10F5F1       # scene just cleared (u8), written by 3D4A
NEXT = 0x10F5F0          # current / next scene (u8)
CHAPTER = 0x10F5EF       # chapters cleared (u8)
TOTAL_TURNS = 0x10F5EC   # total turns (u16), added to at every clear
HERO = 0x1602EE          # protagonist (u16): 0x3DD1 Ark, 0x3DD2 Selain, 0x3DD3 Brad, 0x3DD4 Manami
VARS = 0x15E818          # 200 two-bit story variables, 8 per u16, bits 2*(n%8)
PILOTS, PILOT_SIZE, PILOT_COUNT = 0x172F40, 0x4C, 100   # +0 in use, +2 person (u16), +0x14 kills (u16)
UNITS, UNIT_SIZE, UNIT_COUNT = 0x16A210, 0x54, 140       # +0 in use, +2 unit (u16)

ARK, SELAIN, BRAD, MANAMI = 0x3DD1, 0x3DD2, 0x3DD3, 0x3DD4
BIT = "MNOPQRST"


def h(a): return f"0xH{a:06x}"
def i16(a): return f"0xI{a:06x}"


def var(n, value):
    """Story variable n == value, as two bit conditions on the big-endian halfword."""
    word = VARS + 2 * (n // 8)
    shift = 2 * (n % 8)
    byte, b = (word + 1, shift) if shift < 8 else (word, shift - 8)
    return [f"0x{BIT[b]}{byte:06x}={value & 1}", f"0x{BIT[b + 1]}{byte:06x}={value >> 1}"]


def cleared(scene):
    """The frame the clear routine switches the mode to 0x24, for this scene."""
    return [f"d{h(MODE)}!=36", f"{h(MODE)}=36", f"{h(CLEARED)}={scene}"]


def after_clear(scene):
    """Any frame of the post-clear end events of this scene (recruits register there)."""
    return [f"{h(MODE)}=36", f"{h(CLEARED)}={scene}"]


PLAYING = [f"{h(MODE)}!=7", f"{h(MODE)}!=28", f"{h(MODE)}!=26"]
REAL = [f"{i16(HERO)}>={ARK}", f"{i16(HERO)}<={SELAIN}"]
SUPER = [f"{i16(HERO)}>={BRAD}", f"{i16(HERO)}<={MANAMI}"]


def hero(value): return [f"{i16(HERO)}={value}"]


def trigger(core, alts=()):
    text = "_".join(core)
    for alt in alts:
        text += "S" + "_".join(alt)
    return text


def one_of_scenes(scenes, cond=cleared):
    """Core needs a clear; each scene is an alt group."""
    return [f"d{h(MODE)}!=36", f"{h(MODE)}=36"], [[f"{h(CLEARED)}={s}"] for s in scenes]


# A free pilot or unit record holds number 0xFFFF and zeros: new games set every record so, and
# removing one (3D5A 2000/3000/4000, 800A7E88 for pilots) clears it the same way. Records are
# written whole when the intermission opens (Windows, 2026-12-10: none show during the end events),
# so a number alone says the record is in use; the rules need no in-use flag, which halves them.
def pilot_alts(*people):
    return [[f"{i16(PILOTS + k * PILOT_SIZE + 2)}={p}"] for p in people for k in range(PILOT_COUNT)]


def unit_alts(*units):
    return [[f"{i16(UNITS + k * UNIT_SIZE + 2)}={u}"] for u in units for k in range(UNIT_COUNT)]


A = []


def add(title, description, points, kind, core, alts=()):
    entry = {"id": len(A) + 1, "title": title, "description": description, "points": points}
    if kind:
        entry["type"] = kind
    entry["trigger"] = trigger(core, alts)
    A.append(entry)


# The List Builder keeps the first 4000 characters of a trigger (2026-12-18), and a rule that reads all
# 140 unit records is longer. The host checks the same rule every frame and fires an event
# (src/host/achievement_roster.hpp); the rule stays here as the reference its test compares against.
REFERENCE = {}
TRIGGER_LIMIT = 4000


def roster_event(title, description, points, kind, name, core, alts=()):
    REFERENCE[name] = trigger(core, alts)
    entry = {"id": len(A) + 1, "title": title, "description": description, "points": points}
    if kind:
        entry["type"] = kind
    entry["event"] = name
    A.append(entry)


def stage(title, description, points, scenes, kind="progression", extra=()):
    core, alts = one_of_scenes(scenes)
    if len(scenes) == 1:
        core, alts = cleared(scenes[0]), ()
    add(title, description, points, kind, core + list(extra), alts)


# The set follows RetroAchievements' guidelines (docs/design/achievements-design.md §9): progression
# can not be missed, every ending reached by normal play is a win, descriptions name the route or
# protagonist they need, points are its tiers (up to 5, 10, 25, 50). The hub's own format says 5, 10, 25 or 50 only:
# the 2 and the 3 (the user's choice, 2026-12-15) have to be cleared with it when the list goes in.

# Story progression: every milestone accepts the equivalent stage of each route.
add("Sortie!", "Clear the first stage with any protagonist", 5, "progression",
    [f"d{h(MODE)}!=36", f"{h(MODE)}=36", f"{h(CHAPTER)}=1"])
stage("The Two Halves Meet", 'Clear "The Magnificent Le Cain" or "Fearless! Le Cain\'s Challenge"', 5, [14, 9])
stage("Reunion with the Master", 'Clear "Reunion with My Master"', 5, [28])
stage("Daybreak", 'Clear "Operation Daybreak"', 5, [30])
stage("Turning Point", 'Clear "United Front", "Sortie into Turmoil" or "Return to the Battlefield"', 10, [61, 45, 70])
stage("Fall of the Galactic Empire", 'Clear "Showdown! Face-Off with Emperor Zuul! (Part 2)" or "Decisive Battle Zone (Part 2)"', 10, [138, 141])
stage("Shadow over Axis", 'Clear "Lives, Scattered" or "The Battle for Axis (Part 3)"', 10, [101, 133])
stage("Devil Axis Stopped", 'Clear "Terror! Devil Axis Activates! (Part 2)"', 10, [134])

# Endings, one a route: var10 is 1 after joining OZ at Operation Daybreak, 0 otherwise; var11 is 1 on
# Complete Pacifism, 0 on the Independence Army, and stays 3 on OZ (it is only written in stage 32).
stage("Soldier of OZ", "Defeat the Al-E-Quis and finish the OZ route", 25, [106], "win", var(10, 1))
stage("Freedom Fighters", "Defeat the Al-E-Quis and finish the Independence Army route", 25, [106], "win", var(10, 0) + var(11, 0))
stage("Complete Pacifism", "Defeat the Al-E-Quis and finish the Complete Pacifism route", 25, [106], "win", var(11, 1))

# Branches. Warped Space is only reached when both parts of Desperate Breakthrough end by turn 10.
stage("Into the Muge Universe", 'Go to the Muge universe and clear "The Last Roar" or "A Distant Gamble"', 10, [90, 102], "missable")
stage("Stay and Defend the Earth", "Stay in the Earth Sphere and clear \"Char's Rebellion\"", 10, [103], "missable")
stage("Desperate Measures", 'On the Independence Army route, or fighting alone after Complete Pacifism, clear each part of '
      '"Desperate Breakthrough" in 10 turns or fewer, then clear "Warped Space"', 25, [82], "missable")


# Rivals and hidden recruits: the person is in our pilot table.
def recruit(title, description, points, people, extra=()):
    add(title, description, points, "missable", PLAYING + list(extra), pilot_alts(*people))


def any_of(*conds):
    """One condition true when any of these is (OrNext chain)."""
    return [f"O:{c}" for c in conds[:-1]] + [conds[-1]]


# The four rivals sit in our pilot table as allies in their protagonist's opening chapters
# (Kurtz is in Brad's from the first stage, 2026-12-10 on Windows), so their rules only count
# where the scripts register them for good (docs/gameplay/hidden-elements.md, status rules):
# Ehrlich at the end of S66 (CP) or S123; Rish at the start of S40 (IA) or S51/S108 (OZ) with
# var14 == 2, or the end of S70 (CP); Kurtz at the end of S124 with var21 == 2 (1 is too few
# kills); Aisha by 3D58 in S40 (IA) or S69 (CP), or at the end of S57 (OZ), with var13 == 2.
recruit("Together from Here On", "As Ark, recruit Ehrlich and the Norouz after the opening chapters", 25, [29],
        hero(ARK) + any_of(f"{h(CLEARED)}=66", f"{h(CLEARED)}=123"))
recruit("Sigroon", "As Selain, recruit Rish and the Sigroon after the opening chapters", 10, [30],
        hero(SELAIN) + var(14, 2) + any_of(f"{h(NEXT)}=40", f"{h(NEXT)}=51", f"{h(NEXT)}=108", f"{h(CLEARED)}=70"))
recruit("Time to Settle It", "As Brad on the Independence Army or OZ route, recruit Kurtz and the Virose in "
        "\"Time to Settle It\" with at least 100 kills on Brad's record", 25, [31],
        hero(BRAD) + var(21, 2) + [f"{h(CLEARED)}=124"])
recruit("A Partner from the Stars", "As Manami, recruit Aisha as your co-pilot in place of Lawrence", 10, [32],
        hero(MANAMI) + var(13, 2) + any_of(f"{h(NEXT)}=40", f"{h(NEXT)}=69", f"{h(CLEARED)}=57"))
recruit("Neo Sweden's Champion", "Recruit Allenby and the Noble Gundam", 10, [9])
recruit("Four Survives", "As Ark or Selain, have Kamille recruit Four on the Independence Army or OZ route", 10, [56])
# Rosamia comes out as our pilot in S37 before 3D58 turns her; only S41's persuasion registers
# her, and it alone writes var15 = 1 (S37 writes 0 or 3).
recruit("Cyber Newtype", 'On the Independence Army route, defeat Gates and recruit Rosamia in "Earth Sphere in Chaos"', 10, [59], var(15, 1))
recruit("Fairy of the Byston Well", "Recruit Silky alongside Tod with Garalia on the team and at least 30 kills for Marvel", 10, [182])
add("Minerva X", 'On the Complete Pacifism route, have Koji persuade Minerva X twice in "What We Fight For"', 5, "missable",
    list(PLAYING), unit_alts(264))
# Gato joins in the end events of S49 when the base is held (our flagship there first, or both enemy sides wiped out).
recruit("Nightmare of Solomon", 'On the OZ route, recruit Gato in the GP02A at the end of "The Moon Is Hell!"', 10, [52],
        [f"{h(CLEARED)}=49"])
# var46 is written only at the end of S137, to 0, when Ryoma was on the map and Schwarz stays.
add("The Shadow Lives", 'On the OZ route, keep Schwarz on the team after "Fist of Despair and Sorrow (Part 2)" by deploying Ryoma',
    10, "missable", after_clear(137) + var(46, 0))

# The three are registered in S14's end events, but their records only read as in use by the
# intermission (Windows, 2026-12-10): the rule holds from there until the next clear.
GUNCANNON, GUNDAM, GUNTANK = 54, 55, 58


def has_unit(unit):
    """One condition (an OrNext chain over the records) true when some record has this number,
    for rules that need several units at once (alt groups can only say one)."""
    return [f"O:{i16(UNITS + k * UNIT_SIZE + 2)}={unit}" for k in range(UNIT_COUNT - 1)] + \
           [f"{i16(UNITS + (UNIT_COUNT - 1) * UNIT_SIZE + 2)}={unit}"]


roster_event("No One Left Behind", 'As Ark or Selain, save the Gundam, Guncannon and Guntank in "The Magnificent Le Cain"', 10, "missable",
             "rx_trio_saved",
    PLAYING + [f"{h(CLEARED)}=14"] + REAL + has_unit(GUNDAM) + has_unit(GUNCANNON) + has_unit(GUNTANK))
recruit("Gundam Mk-II Returns", "As Brad or Manami, have Quattro persuade Emma before the Devil Gundam falls to half HP, "
        'then clear "The Gundam That Leads to Ruin" with Emma joining', 5, [53], SUPER)

# Master Asia: a destroyed unit's records are cleared before 24/10 (its instance reads unit 0xFFFF, HP 0,
# no pilot; the weapon and the engine's +0x9A0/+0x9A4 pilot pointers too), so who went down is read from
# the per-character map status D_8015DE90 that 3E1B reads (one byte a character, reset each stage to -1):
# 1 on the map, 0 shot down (801FAFFC), 2 left the map (withdrawals, 8020C664 and others). In S29 his
# 30% HP event withdraws him (2); being shot down is the step 1 → 0.
# F5F1 is the stage being played: loading a stage copies F5F0 into it (custom-campaign.md).
CHARACTER_STATUS = 0x15DE90
MASTER_ASIA = 0x12
add("Undefeated of the East", 'Defeat Master Asia before he retreats at 30% HP in "In the Name of the Shuffle"', 25, "missable",
    [f"{h(CLEARED)}=29", f"{h(CHARACTER_STATUS + MASTER_ASIA)}=0", f"d{h(CHARACTER_STATUS + MASTER_ASIA)}=1"])
add("Meikyo Shisui", "Bring Domon to 130 morale so the God Gundam enters Hyper Mode", 5, None, list(PLAYING), unit_alts(2))

# Battles (design §4.2). The whole exchange is settled before the confirmation page, which can still be
# cancelled, so every rule waits for the frame the map enters state 24 substate 10, after the exchange is
# paid out. Real game (Windows, 2026-12-14), main/sub per frame after 開始:
#   animations on:  24/1, 79, 0/2..0/7 (the animation), 24/4, 80, 24/5..24/7, 80, 24/10, 24/13, 5
#   animations off: 24/1, 75/3..75/9 (the 0x4B chain, HP taken at 75/6), 80, 24/10, 24/13, 5
# Substate 9 (801D5E88) is not on the animation-off path, so it cannot be the signal. State 80 is a
# window both paths open more than once, and it keeps 24's substate byte for its own use, so the edge is
# "24/10 now, not 24/10 the frame before". The participant table at 8018B6E8 still holds the exchange
# until the map is idle again; it is rebuilt by the next battle's substate 0. Cell 0 is the attacker,
# cell 1 the defender (801FB460): +0 handle (ours below 0x60), +4 unit instance (+4 HP, +0x38 main
# pilot), +8 weapon instance (+2 weapon number), +0x14 damage dealt, +0x26 the result of the blow on
# that cell (0x16 miss).
MAP_STATE = 0x172EB0      # the map's state (u8)
SUBSTATE = MAP_STATE + 2
BATTLE_DONE = [f"{h(MAP_STATE)}=24", f"{h(SUBSTATE)}=10", *any_of(f"d{h(MAP_STATE)}!=24", f"d{h(SUBSTATE)}!=10")]
CELL = (0x18B6E8, 0x18B744)
MISS = 0x16


def at(pointer, *offsets):
    """AddAddress through a big-endian pointer (0xG; 0xX is little-endian), and pointers in what it
    points at: an N64 address, masked to RDRAM."""
    out = [f"I:0xG{pointer:06x}&16777215"]
    out += [f"I:0xG{o:06x}&16777215" for o in offsets]
    return out


def ours(c): return f"{i16(CELL[c])}<96"
def weapon(c, number): return at(CELL[c] + 8) + [f"{i16(2)}={number}"]
def hit(c): return [ours(c), f"{i16(CELL[c] + 0x14)}>0", f"{h(CELL[1 - c] + 0x26)}!={MISS}"]
def destroyed(c): return at(CELL[c] + 4) + [f"{i16(4)}=0"]


def shot_down_with(weapon_number):
    """Our side (attacking, or countering) hit with the weapon and the other side fell."""
    return [hit(c) + destroyed(1 - c) + weapon(c, weapon_number) for c in (0, 1)]


add("Overkill", "Deal 65,535 damage, the most one blow can count, in one blow", 25, None, BATTLE_DONE,
    [hit(c) + [f"{i16(CELL[c] + 0x14)}=65535"] for c in (0, 1)])
add("Sekiha Love Love Tenkyoken", "Shoot down an enemy with Sekiha Love Love Tenkyoken", 10, None, BATTLE_DONE, shot_down_with(1216))
add("Shuffle Alliance", "Shoot down an enemy with the Shuffle Alliance Fist", 10, None, BATTLE_DONE, shot_down_with(1217))
add("Final Dynamic Special", "Shoot down an enemy with the Final Dynamic Special", 10, None, BATTLE_DONE, shot_down_with(1225))
add("Tenryu Mametsujin", "As Brad, shoot down an enemy with Earthgain and Virose's Shorai Tenryu Mametsujin", 25, "missable",
    BATTLE_DONE, shot_down_with(1219))

# Upgrades.
# The five levels sit in a row (+0x4C..+0x50): four as one 32-bit word, all equal to a byte b exactly
# when the word is b * 0x01010101 (the same in either byte order), and the fifth on its own.
LEVELS = 0x4C             # unit record: five upgrade levels (HP, EN, mobility, armour, limit)
SAME4 = 0x01010101
EW = [116, 121, 125, 129, 131]   # Altron, Wing Zero, Sandrock, Deathscythe Hell, Heavyarms Custom
roster_event("Endless Waltz", "Fully upgrade any one of the five Gundam Wing units to unlock its Custom form", 5, None, "ew_custom",
    list(PLAYING), unit_alts(*EW))
roster_event("Ugly Duckling", "Raise all five upgrade categories to level 15 on a single unit that can reach it", 25, None,
             "upgrades_all_15", list(PLAYING),
    [[f"0xX{UNITS + k * UNIT_SIZE + LEVELS:06x}={15 * SAME4}", f"{h(UNITS + k * UNIT_SIZE + LEVELS + 4)}=15"]
     for k in range(UNIT_COUNT)])

# Added after the 36 above (2026-12-15), so their ids stay.
COMBINATIONS = [*range(1215, 1218), *range(1219, 1233), *range(1237, 1245)]  # 1218, 1233–1236 are not
add("Combination Attack", "Hit an enemy with a Combination Attack", 5, None, BATTLE_DONE,
    [hit(c) + weapon(c, n) for c in (0, 1) for n in COMBINATIONS])


# A MAP shot's kills are decided and gone inside one call, with nothing left in memory to say who did
# it: the host counts them and fires the event (src/host/achievement_kills.hpp, around 801FE068).
def event(title, description, points, name):
    A.append({"id": len(A) + 1, "title": title, "description": description, "points": points, "event": name})


event("Clean Sweep", "Shoot down five enemies with one shot of a MAP weapon", 10, "map_weapon_five")
roster_event("Operation Meteor", "Have the Custom forms of all five Gundam Wing units at once", 25, None, "ew_custom_all",
    PLAYING + [c for unit in EW for c in has_unit(unit)])
recruit("Roze and the Zeron", "Have Takeru shoot down Marg while Roze is on the map, then persuade Roze there and again in a later stage",
        10, [140])
add("Red Qubeley", "Recruit Ple and Ple-Two, stay in the Earth Sphere and choose red for Ple-Two's Qubeley Mk-II", 10, "missable",
    list(PLAYING), unit_alts(323))
recruit("Quess Comes Home", 'In "Screaming Space", recruit Quess by having Amuro shoot down Char before the second player phase '
        "after the Ra Cailum reaches Axis, with Quess still on the map", 10, [284])

# Leaderboard: total turns when the final stage is cleared.
final = "_".join(cleared(106))
boards = [{"id": 1, "title": "Fastest Commander", "description": "Fewest total turns to clear the final stage",
           "format": "value", "lower_is_better": True,
           "mem": f"STA:{final}::CAN:0=1::SUB:{final}::VAL:{i16(TOTAL_TURNS)}"}]

# Rich presence: protagonist, chapter and stage.
titles = {}
for f in glob.glob(str(root / "content/stages/scene-*.json")):
    n = int(re.findall(r"\d+", Path(f).name)[-1])
    t = json.load(open(f, encoding="utf-8")).get("title") or {}
    t = t.get("en") if isinstance(t, dict) else t
    if t:
        titles[n] = t
rp = ["Lookup:Hero", f"{ARK}=Ark", f"{SELAIN}=Selain", f"{BRAD}=Brad", f"{MANAMI}=Manami", "",
      "Lookup:Stage"] + [f"{n}={titles[n]}" for n in sorted(titles)] + ["",
      "Format:Num", "FormatType=VALUE", "",
      "Display:",
      f"?{h(MODE)}=7?At the title screen",
      # 4, and 0x12-0x15 right after a save is loaded into the intermission.
      *[f"?{h(MODE)}={m}?@Hero({i16(HERO)}) | Chapter @Num({h(CHAPTER)}) cleared | Intermission before @Stage({h(NEXT)})"
        for m in (4, 0x12, 0x13, 0x14, 0x15)],
      f"@Hero({i16(HERO)}) | Chapter @Num({h(CHAPTER)}) cleared | @Stage({h(NEXT)})"]

# The launcher's built-in icons (SPEC.md `icon`), by title; ":colour" picks the tile colour.
ICONS = {
    "Sortie!": "rocket",
    "The Two Halves Meet": "together:blue",
    "Reunion with the Master": "swords:orange",
    "Daybreak": "sun",
    "Turning Point": "compass",
    "Fall of the Galactic Empire": "castle:purple",
    "Shadow over Axis": "moon",
    "Devil Axis Stopped": "skull:red",
    "Soldier of OZ": "trophy:blue",
    "Freedom Fighters": "trophy:green",
    "Complete Pacifism": "trophy",
    "Into the Muge Universe": "sparkles:purple",
    "Stay and Defend the Earth": "shield:blue",
    "Desperate Measures": "timer:red",
    "Together from Here On": "together:green",
    "Sigroon": "anchor",
    "Time to Settle It": "swords:red",
    "A Partner from the Stars": "star:pink",
    "Neo Sweden's Champion": "crown:pink",
    "Four Survives": "heart:purple",
    "Cyber Newtype": "bolt:purple",
    "Fairy of the Byston Well": "magic:green",
    "Minerva X": "heart:pink",
    "Nightmare of Solomon": "bomb:orange",
    "The Shadow Lives": "ghost",
    "No One Left Behind": "shield:green",
    "Gundam Mk-II Returns": "unlock:blue",
    "Undefeated of the East": "crown:red",
    "Meikyo Shisui": "sparkles:gold",
    "Overkill": "bomb:red",
    "Sekiha Love Love Tenkyoken": "heart:red",
    "Shuffle Alliance": "together:orange",
    "Final Dynamic Special": "flame:orange",
    "Tenryu Mametsujin": "sword:cyan",
    "Endless Waltz": "endless",
    "Ugly Duckling": "build",
    "Combination Attack": "swords:cyan",
    "Clean Sweep": "crosshair:red",
    "Operation Meteor": "star",
    "Roze and the Zeron": "key:pink",
    "Red Qubeley": "gem:red",
    "Quess Comes Home": "gift:pink",
}
BUILT_IN = set("""trophy star crown medal award flag done skull ghost swords sword shield heart target crosshair bomb
flame bolt timer hourglass fast slow gem coins key unlock secret map compass mountain steps castle anchor rocket car
controller puzzle book music fish leaf bug sparkles magic gift dice together build sun moon endless""".split())
COLOURS = {"gold", "orange", "red", "pink", "purple", "blue", "cyan", "green", "gray"}
assert set(ICONS) == {a["title"] for a in A}, "every achievement needs an icon"
# Keep List Builder uploads and translations across rule rebuilds. Match by English
# title so a reordered list cannot silently assign another achievement's artwork.
presentation = json.loads(Path(__file__).with_name("presentation.json").read_text(encoding="utf-8"))
assert presentation.keys() <= ICONS.keys()
for a in A:
    item = presentation.get(a["title"])
    if item is None:  # New achievement, pending its first upload.
        name, _, colour = ICONS[a["title"]].partition(":")
        assert name in BUILT_IN and (not colour or colour in COLOURS), a["title"]
        a["icon"] = ICONS[a["title"]]
        continue
    assert re.fullmatch(r"/media/ach/srw64-recomp/[0-9a-f]{16}\.png", item["icon"])
    assert set(item["tr"]) == {"zh-Hans", "zh-Hant", "ko"}
    for text in item["tr"].values():
        assert 0 < len(text["title"]) <= 80 and 0 < len(text["description"]) <= 240
    a["icon"] = item["icon"]
    a["tr"] = item["tr"]

doc = {
    "format": 1,
    "game": "srw64-recomp",
    "source": "memory",
    "console": "n64",
    "versions": ">=0.5.5",
    "achievements": A,
    "leaderboards": boards,
    "rich_presence": "\n".join(rp),
}

names = [a["title"] for a in A]
assert all(len(a["description"]) <= 255 for a in A), "RetroAchievements' description limit"
assert len(names) == len(set(names)), "duplicate titles"
assert all(a["points"] in (5, 10, 25, 50) for a in A)   # SPEC.md allows only these
assert all(len(a.get("trigger", "")) <= TRIGGER_LIMIT for a in A), "too long for the List Builder: use roster_event"
if reference:
    out.write_text(json.dumps(REFERENCE, indent=1) + "\n", encoding="utf-8")
    print(len(REFERENCE), "reference rules")
    sys.exit(0)
out.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
print(len(A), "achievements,", sum(a["points"] for a in A), "points,", out.stat().st_size, "bytes")
