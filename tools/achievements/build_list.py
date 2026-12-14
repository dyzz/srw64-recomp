"""Builds the Recomp Achievements memory list for Marchwind64 (srw64-recomp), docs/design/achievements.md.

RecompLauncher hosts the list: paste tools/achievements/srw64-recomp.json into the developer hub
(PC recomps, Achievements) after changing a rule here and running this again.

Addresses are RDRAM offsets (KSEG0 minus 0x80000000). N64 values are big-endian:
0xH = 8-bit, 0xI = 16-bit BE, 0xM..0xT = bits 0..7 of a byte.
Usage: python tools/achievements/build_list.py [out.json]
"""
import glob
import json
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[2]
out = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "tools/achievements/srw64-recomp.json"

MODE = 0x15DA02          # game mode (u8): 0x24 after a stage clear (3D4A), 7 title, 0x1C title demo, 0x1A karaoke
CLEARED = 0x10F5F1       # scene just cleared (u8), written by 3D4A
NEXT = 0x10F5F0          # current / next scene (u8)
CHAPTER = 0x10F5EF       # chapters cleared (u8)
TOTAL_TURNS = 0x10F5EC   # total turns (u16), added to at every clear
HERO = 0x1602EE          # protagonist (u16): 0x3DD1 Ark, 0x3DD2 Selain, 0x3DD3 Brad, 0x3DD4 Manami
VARS = 0x15E818          # 200 two-bit story variables, 8 per u16, bits 2*(n%8)
PARTS = 0x15E990         # 18 parts, u8 held count then u8 fitted count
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


def part(n, at_least=1): return f"{h(PARTS + 2 * n)}>={at_least}"


HARO, PSYCOFRAME, NEW_Z = 2, 3, 14

A = []


def add(title, description, points, kind, core, alts=()):
    entry = {"id": len(A) + 1, "title": title, "description": description, "points": points}
    if kind:
        entry["type"] = kind
    entry["trigger"] = trigger(core, alts)
    A.append(entry)


def stage(title, description, points, scenes, kind="progression", extra=()):
    core, alts = one_of_scenes(scenes)
    if len(scenes) == 1:
        core, alts = cleared(scenes[0]), ()
    add(title, description, points, kind, core + list(extra), alts)


# Story progression: every milestone accepts the equivalent stage of each route.
stage("Sortie!", "Clear the first stage", 5, [], extra=())
A[-1]["trigger"] = trigger([f"d{h(MODE)}!=36", f"{h(MODE)}=36", f"{h(CHAPTER)}=1"])
stage("The Two Halves Meet", 'Clear "The Magnificent Le Cain" or "Fearless! Le Cain\'s Challenge"', 5, [14, 9])
stage("Reunion with the Master", 'Clear "Reunion with My Master"', 5, [28])
stage("Daybreak", 'Clear "Operation Daybreak"', 5, [30])
stage("House Divided", 'Clear "The Moon Is Hell!", "Moon Attack", "OZ Divided (Part 2)" or "What We Fight For"', 10, [49, 50, 128, 66])
stage("Turning Point", 'Clear "United Front", "Sortie into Turmoil" or "Return to the Battlefield"', 10, [61, 45, 70])
stage("Fall of the Galactic Empire", 'Clear "Showdown! Face-Off with Emperor Zuul! (Part 2)" or "Decisive Battle Zone (Part 2)"', 10, [138, 141])
stage("Shadow over Axis", 'Clear "Lives, Scattered" or "The Battle for Axis (Part 3)"', 10, [101, 133])
stage("Wake from the Nightmare", 'Clear "Nightmare, Once More" or "A Nightmare with No Waking"', 10, [89, 139])
stage("Devil Axis Stopped", 'Clear "Terror! Devil Axis Activates! (Part 2)"', 10, [134])
stage("Screaming Space", 'Clear "Screaming Space"', 10, [105])
stage("The Future in Our Hands", "Defeat the Al-E-Quis and clear the final stage", 50, [106], kind="win")

# Routes: var10 is 1 after joining OZ at Operation Daybreak, 0 otherwise; var11 is 1 on Complete
# Pacifism, 0 on the Independence Army, and stays 3 on OZ (it is only written in stage 32).
stage("Soldier of OZ", 'Clear the final stage after siding with OZ at "Operation Daybreak"', 25, [106], "missable", var(10, 1))
stage("Freedom Fighters", "Clear the final stage on the Independence Army route", 25, [106], "missable", var(10, 0) + var(11, 0))
stage("Complete Pacifism", "Clear the final stage on the Complete Pacifism route", 25, [106], "missable", var(11, 1))

# The four protagonists' opening chapters.
stage("Flux", "Clear the opening chapters with Ark", 5, [14], None, hero(ARK))
stage("Amid the Gunsmoke", "Clear the opening chapters with Selain", 5, [14], None, hero(SELAIN))
stage("Hot-Blooded Fighter", "Clear the opening chapters with Brad", 5, [9], None, hero(BRAD))
stage("Launch, Simurgh!", "Clear the opening chapters with Manami", 5, [9], None, hero(MANAMI))

# Branches.
stage("Death Match on Lantau", 'Clear "Death Match! Showdown on Lantau Island (Part 2)"', 10, [129], "missable")
stage("Hunting the Hunter", "Clear \"Empress Janera's Human Hunt\"", 10, [80], "missable")
stage("Into the Muge Universe", 'Go to the Muge universe and clear "The Last Roar" or "A Distant Gamble"', 10, [90, 102], "missable")
stage("Stay and Defend the Earth", "Stay in the Earth Sphere and clear \"Char's Rebellion\"", 10, [103], "missable")
stage("Desperate Measures", 'Clear both parts of "Desperate Breakthrough" within 10 turns each and clear "Warped Space"', 10, [82], "missable")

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
recruit("Together from Here On", "As Ark, recruit Ehrlich", 25, [29],
        hero(ARK) + any_of(f"{h(CLEARED)}=66", f"{h(CLEARED)}=123"))
recruit("Sigroon", "As Selain, recruit Rish", 10, [30],
        hero(SELAIN) + var(14, 2) + any_of(f"{h(NEXT)}=40", f"{h(NEXT)}=51", f"{h(NEXT)}=108", f"{h(CLEARED)}=70"))
recruit("Time to Settle It", 'As Brad, recruit Kurtz: Brad needs 100 kills when Kurtz falls in "Time to Settle It"', 25, [31],
        hero(BRAD) + var(21, 2) + [f"{h(CLEARED)}=124"])
recruit("A Partner from the Stars", "As Manami, recruit Aisha", 10, [32],
        hero(MANAMI) + var(13, 2) + any_of(f"{h(NEXT)}=40", f"{h(NEXT)}=69", f"{h(CLEARED)}=57"))
recruit("Across Enemy Lines", "Recruit Aina", 5, [51])
recruit("Neo Sweden's Champion", "Recruit Allenby", 10, [9])
recruit("Pilot of the Bastole", "Recruit Garalia", 5, [185])
recruit("Four Survives", "Recruit Four", 10, [56])
recruit("Expert of Justice", "Recruit Ginrei", 5, [154])
# Rosamia comes out as our pilot in S37 before 3D58 turns her; only S41's persuasion registers
# her, and it alone writes var15 = 1 (S37 writes 0 or 3).
recruit("Cyber Newtype", "Recruit Rosamia", 10, [59], var(15, 1))
recruit("Taurus Pilot", "Recruit Hilde", 5, [266, 86])
recruit("Changed Allegiance", "Recruit Tod", 10, [186])
recruit("Fairy of the Byston Well", "Recruit Silky", 10, [182])
recruit("Roze and the Zeron", "Recruit Roze", 10, [140])
recruit("Elpeo Ple", "Recruit Ple", 5, [54])
recruit("Sisters Reunited", "Recruit Ple-Two", 10, [57])
recruit("Quess Comes Home", "Recruit Quess", 10, [284])
# Kyral is deployed on our side when S104's first wave falls and joins (3D58) only if he is still
# on the map when the last wave falls; nothing records that, so he counts when S104 is cleared.
recruit("Mandala Gundam", "Recruit Kyral", 10, [10], [f"{h(CLEARED)}=104"])
recruit("Double Spazer", "Recruit Naida", 5, [116])
recruit("Kirika Joins", "Recruit Kirika", 5, [115])
recruit("Gundam Mk-II Returns", "As Brad or Manami, recruit Emma", 5, [53], SUPER)
recruit("Greimkaiser", "As Ark or Selain, recruit Gale", 5, [206], REAL)
recruit("From the Neo Zeon Side", "Recruit Mashymre or Chara", 5, [58, 246])
add("Minerva X", "Obtain Minerva X", 5, "missable", list(PLAYING), unit_alts(264))

# Parts and pilots.
add("Beyond 50%", 'As Ark or Selain, clear "The Magnificent Le Cain" with the Psycoframe in hand', 10, "missable",
    cleared(14) + REAL + [part(PSYCOFRAME)])
add("Two Haros", "Hold two Haros at once", 10, "missable", PLAYING + [part(HARO, 2)])
add("Super Alloy New Z", "Obtain Super Alloy New Z", 10, "missable", PLAYING + [part(NEW_Z)])
add("Hangar Full of Parts", "Hold every one of the 18 kinds of Enhancement Parts at once", 25, None,
    PLAYING + [part(n) for n in range(18)])
add("Ace of Aces", "Have one pilot reach 100 kills", 10, None, list(PLAYING),
    [[f"{i16(PILOTS + k * PILOT_SIZE + 0x14)}>=100"] for k in range(PILOT_COUNT)])

# The second set (docs/design/achievements-design.md §4.1), added after the first so the ids above stay.
FUNDS = 0x10F5F4          # funds (u32)
MAP_STATE = 0x172EB0      # the map's state (u8): 0x54 is GAME OVER (forced_game_over.hpp)
LEVELS, CAP = 0x4C, 0x51  # unit record: five upgrade levels (HP, EN, mobility, armour, limit), then +0x51 the cap
GUNCANNON, GUNDAM, GUNTANK = 54, 55, 58
EW = [116, 121, 125, 129, 131]   # Altron, Wing Zero, Sandrock, Deathscythe Hell, Heavyarms Custom
GOD_GUNDAM_H, NEUE_ZIEL, RED_QUBELEY = 2, 79, 323
GATO = 52


def has_unit(unit):
    """One condition (an OrNext chain over the records) true when some record has this number,
    for rules that need several units at once (alt groups can only say one)."""
    return [f"O:{i16(UNITS + k * UNIT_SIZE + 2)}={unit}" for k in range(UNIT_COUNT - 1)] + \
           [f"{i16(UNITS + (UNIT_COUNT - 1) * UNIT_SIZE + 2)}={unit}"]


# Gato joins in the end events of S49 when our flagship reaches the base first.
recruit("Nightmare of Solomon", 'On the OZ route, recruit Gato: your flagship must reach the base first in "The Moon Is Hell!"', 10, [GATO],
        [f"{h(CLEARED)}=49"])
# var46 is written only at the end of S137, to 0, when Ryo was on the map and Schwarz stays.
add("The Shadow Lives", 'On the OZ route, keep Schwarz alive: sortie Ryo in "Fists of Despair and Sorrow (Part 2)"', 10, "missable",
    after_clear(137) + var(46, 0))
# The three are registered in S14's end events, but their records only read as in use by the
# intermission (Windows, 2026-12-10): the rule holds from there until the next clear.
add("No One Left Behind", 'As Ark or Selain, bring the Gundam, Guncannon and Guntank through "The Magnificent Le Cain"', 10, "missable",
    PLAYING + [f"{h(CLEARED)}=14"] + REAL + has_unit(GUNDAM) + has_unit(GUNCANNON) + has_unit(GUNTANK))
add("Red Qubeley", "Obtain the red Qubeley Mk-II", 10, "missable", list(PLAYING), unit_alts(RED_QUBELEY))
add("Neue Ziel", "Obtain the Neue Ziel", 5, "missable", list(PLAYING), unit_alts(NEUE_ZIEL))

# Upgrades.
# The five levels sit in a row (+0x4C..+0x50): four as one 32-bit word, all equal to a byte b exactly
# when the word is b * 0x01010101 (the same in either byte order), and the fifth on its own.
SAME4 = 0x01010101
add("Full Tune", "Upgrade all five stats of one unit to its limit", 5, None, list(PLAYING),
    [[f"{h(UNITS + k * UNIT_SIZE + CAP)}>0", f"B:{h(UNITS + k * UNIT_SIZE + CAP)}*{SAME4}",
      f"0xX{UNITS + k * UNIT_SIZE + LEVELS:06x}=0", f"{h(UNITS + k * UNIT_SIZE + LEVELS + 4)}={h(UNITS + k * UNIT_SIZE + CAP)}"]
     for k in range(UNIT_COUNT)])
add("Endless Waltz", "Fully upgrade one of the five Gundams from Gundam Wing so it changes into its Custom version", 5, None,
    list(PLAYING), unit_alts(*EW))
add("Operation Meteor", "Have all five Custom Gundams at once", 25, None,
    PLAYING + [c for unit in EW for c in has_unit(unit)])
add("Ugly Duckling", "Upgrade all five stats of one unit to level 15", 25, None, list(PLAYING),
    [[f"0xX{UNITS + k * UNIT_SIZE + LEVELS:06x}={15 * SAME4}", f"{h(UNITS + k * UNIT_SIZE + LEVELS + 4)}=15"]
     for k in range(UNIT_COUNT)])

# Pilots and funds.
add("Ace Bonus", "Have one pilot reach 20 kills", 5, None, list(PLAYING),
    [[f"{i16(PILOTS + k * PILOT_SIZE + 0x14)}>=20"] for k in range(PILOT_COUNT)])
add("Veteran", "Have one pilot reach level 60", 10, None, list(PLAYING),
    [[f"{h(PILOTS + k * PILOT_SIZE + 5)}>=60"] for k in range(PILOT_COUNT)])
add("War Chest", "Hold 3,000,000 in funds", 10, None, PLAYING + [f"0xG{FUNDS:06x}>=3000000"])
add("Meikyo Shisui", "Bring Domon to 130 morale so the God Gundam enters Hyper Mode", 5, None, list(PLAYING), unit_alts(GOD_GUNDAM_H))

# Clears by the protagonist's kind.
stage("Real Robot Front", "Clear the final stage as Ark or Selain", 10, [106], None, REAL)
stage("Super Robot Spirit", "Clear the final stage as Brad or Manami", 10, [106], None, SUPER)
add("Mission Failed", "See the GAME OVER screen", 5, None, PLAYING + [f"d{h(MAP_STATE)}!=84", f"{h(MAP_STATE)}=84"])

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
SUBSTATE = MAP_STATE + 2
BATTLE_DONE = [f"{h(MAP_STATE)}=24", f"{h(SUBSTATE)}=10", *any_of(f"d{h(MAP_STATE)}!=24", f"d{h(SUBSTATE)}!=10")]
CELL = (0x18B6E8, 0x18B744)
MISS = 0x16
COMBINATIONS = [*range(1215, 1218), *range(1219, 1233), *range(1237, 1245)]  # 1218, 1233–1236 are not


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


def with_weapon(numbers, ko):
    """Our side (attacking, or countering) hit with one of the weapons; ko: and the other side fell."""
    return [hit(c) + (destroyed(1 - c) if ko else []) + weapon(c, n) for c in (0, 1) for n in numbers]


add("Combination Attack", "Hit an enemy with a Combination Attack", 5, None, BATTLE_DONE, with_weapon(COMBINATIONS, False))
add("Sekiha Love-Love Tenkyoken", "Shoot down an enemy with Sekiha Love-Love Tenkyoken", 10, None, BATTLE_DONE, with_weapon([1216], True))
add("Shuffle Alliance", "Shoot down an enemy with the Shuffle Alliance Fist", 10, None, BATTLE_DONE, with_weapon([1217], True))
add("Final Dynamic Special", "Shoot down an enemy with the Final Dynamic Special", 10, None, BATTLE_DONE, with_weapon([1225], True))
add("Tenryu Mametsujin", "Shoot down an enemy with Shourai Tenryu Mametsujin", 10, "missable", BATTLE_DONE, with_weapon([1219], True))
add("Five Digits", "Deal 30,000 damage or more in one blow", 10, None, BATTLE_DONE,
    [hit(c) + [f"{i16(CELL[c] + 0x14)}>=30000"] for c in (0, 1)])
add("Counter Stop", "Deal 65,535 damage, the most one blow can count, in one blow", 25, None, BATTLE_DONE,
    [hit(c) + [f"{i16(CELL[c] + 0x14)}=65535"] for c in (0, 1)])
# Master Asia leaves S29 at 30% HP (an HP event, then 3D4A); shot down from above that he falls instead.
# F5F1 is the stage being played: loading a stage copies F5F0 into it (custom-campaign.md).
# Master Asia: a destroyed unit's records are cleared before 24/10 (its instance reads unit 0xFFFF, HP 0,
# no pilot; the weapon and the engine's +0x9A0/+0x9A4 pilot pointers too), so who went down is read from
# the per-character map status D_8015DE90 that 3E1B reads (one byte a character, reset each stage to -1):
# 1 on the map, 0 shot down (801FAFFC), 2 left the map (withdrawals, 8020C664 and others). In S29 his
# 30% HP event withdraws him (2); being shot down is the step 1 → 0.
CHARACTER_STATUS = 0x15DE90
MASTER_ASIA = 0x12
add("Undefeated of the East", "Shoot down Master Asia before he withdraws", 10, "missable",
    [f"{h(CLEARED)}=29", f"{h(CHARACTER_STATUS + MASTER_ASIA)}=0", f"d{h(CHARACTER_STATUS + MASTER_ASIA)}=1"])

# Two kills no memory rule can see: decided and gone inside one call, with nothing left in
# memory to say who did it. The host counts them and fires an event
# (src/host/achievement_kills.hpp, around 801D8110 and 801FE068).
def event(title, description, points, kind, name):
    entry = {"id": len(A) + 1, "title": title, "description": description, "points": points}
    if kind:
        entry["type"] = kind
    entry["event"] = name
    A.append(entry)


event("Mission Complete", "Shoot down an enemy with the spirit Self-Destruct", 5, None, "self_destruct_kill")
event("Clean Sweep", "Shoot down five enemies with one shot of a MAP weapon", 10, None, "map_weapon_five")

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
assert len(names) == len(set(names)), "duplicate titles"
assert all(a["points"] in (5, 10, 25, 50) for a in A)
out.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
print(len(A), "achievements,", sum(a["points"] for a in A), "points,", out.stat().st_size, "bytes")
