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


def pilot_alts(*people):
    return [[f"{h(PILOTS + k * PILOT_SIZE)}!=0", f"{i16(PILOTS + k * PILOT_SIZE + 2)}={p}"]
            for p in people for k in range(PILOT_COUNT)]


def unit_alts(unit):
    return [[f"{h(UNITS + k * UNIT_SIZE)}!=0", f"{i16(UNITS + k * UNIT_SIZE + 2)}={unit}"]
            for k in range(UNIT_COUNT)]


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
    [[f"{h(PILOTS + k * PILOT_SIZE)}!=0", f"{i16(PILOTS + k * PILOT_SIZE + 0x14)}>=100"] for k in range(PILOT_COUNT)])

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
