"""The Recomp Achievements list (tools/achievements, docs/design/achievements.md).

The list in the repository is what build_list.py writes, and every rule, the leaderboard and
the rich presence script parse in the rcheevos the library carries; a few scenes played on fake
RDRAM (tests/native_achievements.c) fire what they should and nothing else.
"""
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIST = ROOT / "tools/achievements/srw64-recomp.json"
SDK = ROOT / "src/thirdparty/rl-achievements"
RC = SDK / "third_party/rcheevos"


class AchievementListTest(unittest.TestCase):
    def test_list_is_what_the_generator_writes(self):
        with tempfile.TemporaryDirectory() as temporary:
            out = Path(temporary) / "list.json"
            subprocess.run([sys.executable, str(ROOT / "tools/achievements/build_list.py"), str(out)],
                           check=True, capture_output=True)
            self.assertEqual(out.read_bytes(), LIST.read_bytes(), "run tools/achievements/build_list.py")

    def test_format(self):
        doc = json.loads(LIST.read_text(encoding="utf-8"))
        self.assertEqual((doc["format"], doc["game"], doc["source"], doc["console"]), (1, "srw64-recomp", "memory", "n64"))
        ids = [a["id"] for a in doc["achievements"]]
        self.assertEqual(len(ids), len(set(ids)))
        for a in doc["achievements"]:
            self.assertIn(a["points"], (1, 2, 3, 4, 5, 10, 25, 50))
            self.assertIn(a.get("type"), (None, "progression", "win", "missable"))
            self.assertTrue(a["title"] and a["description"])
            self.assertTrue(bool(a.get("trigger")) != bool(a.get("event")), a["title"])
        self.assertTrue(any(a.get("type") == "win" for a in doc["achievements"]))

    def test_rules_on_fake_rdram(self):
        compiler = shutil.which("clang") or shutil.which("cc") or shutil.which("gcc")
        if not compiler:
            self.skipTest("no C compiler")
        sources = [ROOT / "tests/native_achievements.c", SDK / "third_party/cjson/cJSON.c",
                   *sorted((RC / "src/runtime").glob("*.c")), *sorted((RC / "src/util").glob("*.c"))]
        with tempfile.TemporaryDirectory() as temporary:
            program = Path(temporary) / "native_achievements"
            build = subprocess.run([compiler, "-O1", "-DRC_DISABLE_LUA", "-I", str(RC / "include"), "-I", str(RC / "src"),
                                    "-I", str(SDK / "third_party/cjson"), *map(str, sources), "-o", str(program)],
                                   capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            result = subprocess.run([str(program), str(LIST)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = dict(line.split(":", 1) for line in result.stdout.splitlines() if ":" in line)
        total = sum("trigger" in a for a in json.loads(LIST.read_text(encoding="utf-8"))["achievements"])
        self.assertIn(f"achievements {total}/{total}, leaderboard OK, rich presence OK", result.stdout)
        # 26, 35, 36 and 39 are host events now (test_roster_events_match_their_rules): their scenes fire nothing here.
        expect = {
            "boot": "", "title": "", "new game (Ark)": "",
            "clear stage 1 (S2)": " [1 Sortie!]",
            "clear S14": " [2 The Two Halves Meet]",
            "S123 end, Ehrlich": " [15 Together from Here On]",
            "title demo battle with Minerva X (guarded)": "",
            "intermission with Minerva X": " [23 Minerva X]",
            "final stage (OZ)": " [9 Soldier of OZ] {board 63}",
            "final stage (Manami, Complete Pacifism)": " [11 Complete Pacifism] {board 7}",
            "final stage again (Independence Army)": " [10 Freedom Fighters] {board 14}",
            "new game (Brad), Kurtz in the table": "",
            "S124 end, too few kills": "",
            "S124 end, Kurtz joins": " [17 Time to Settle It]",
            "S37, Rosamia in the table": "",
            "S41, Rosamia persuaded": " [21 Cyber Newtype]",
            "S14 cleared, two of the three": " [2 The Two Halves Meet]",
            "S14 cleared, all three": "",
            "four stats at 15": "",
            "five stats at 15": "",
            "Wing Zero Custom": "",
            "God Gundam H": " [29 Meikyo Shisui]",
            "four Customs": "",
            "five Customs": "",
            "Roze, red Qubeley, Quess": " [40 Roze and the Zeron] [41 Red Qubeley] [42 Quess Comes Home]",
            "S49, Gato deployed": "",
            "S49 cleared with Gato": " [1 Sortie!] [24 Nightmare of Solomon]",
            "S137 end, Schwarz gone": "",
            "S137 end, Schwarz stays": " [25 The Shadow Lives]",
            "Love Love Tenkyoken settled, not played": "",
            "Shuffle Alliance misses": "",
            "Shuffle Alliance hits, the enemy stands": " [37 Combination Attack]",
            "an enemy deals 40,000": "",
            "65,534 damage": "",
            "Final Dynamic Special for 65,535": " [30 Overkill] [33 Final Dynamic Special]",
            "countered with Tenryu Mametsujin": " [34 Tenryu Mametsujin]",
            "Love Love Tenkyoken shoots one down": " [31 Sekiha Love Love Tenkyoken]",
            "Shuffle Alliance shoots one down": " [32 Shuffle Alliance]",
            "clear S4": "",
            "clear S9 alone": " [2 The Two Halves Meet]",
            "clear S14 alone": " [2 The Two Halves Meet]",
            "clear S28 alone": " [3 Reunion with the Master]",
            "clear S30 alone": " [4 Daybreak]",
            "clear S61 alone": " [5 Turning Point]",
            "clear S45 alone": " [5 Turning Point]",
            "clear S70 alone": " [5 Turning Point]",
            "clear S138 alone": " [6 Fall of the Galactic Empire]",
            "clear S141 alone": " [6 Fall of the Galactic Empire]",
            "clear S101 alone": " [7 Shadow over Axis]",
            "clear S133 alone": " [7 Shadow over Axis]",
            "clear S134 alone": " [8 Devil Axis Stopped]",
            "clear S90 alone": " [12 Into the Muge Universe]",
            "clear S102 alone": " [12 Into the Muge Universe]",
            "clear S103 alone": " [13 Stay and Defend the Earth]",
            "clear S82 alone": " [14 Desperate Measures]",
            "Rish in S40, var14 1": "",
            "Rish in S40, var14 2": " [16 Sigroon]",
            "Rish in S51": " [16 Sigroon]",
            "Rish in S108": " [16 Sigroon]",
            "Rish in S50": "",
            "Rish at the end of S70": " [5 Turning Point] [16 Sigroon]",
            "Rish in S40 as Ark": "",
            "Aisha in S40, var13 1": "",
            "Aisha in S40, var13 2": " [18 A Partner from the Stars]",
            "Aisha in S69": " [18 A Partner from the Stars]",
            "Aisha at the end of S57": " [18 A Partner from the Stars]",
            "Aisha in S40 as Selain": "",
            "Ehrlich in S50": "",
            "Ehrlich at the end of S66": " [15 Together from Here On]",
            "Allenby joins": " [19 Neo Sweden's Champion]",
            "Four joins": " [20 Four Survives]",
            "Silky joins": " [22 Fairy of the Byston Well]",
            "Emma joins Ark": "",
            "Emma joins Brad": " [27 Gundam Mk-II Returns]",
            "Master Asia withdraws": "",
            "Master Asia shot down": " [28 Undefeated of the East]",
        }
        # The rivals are allies in the opening chapters: none of their four may fire there.
        for rival in ("Together from Here On", "Sigroon", "Time to Settle It", "A Partner from the Stars"):
            self.assertNotIn(rival, lines["Brad's opening chapters"])
        for scene, fired in expect.items():
            self.assertEqual(lines.get(scene), fired, scene)
        self.assertEqual(lines["presence"].strip(), "Ark | Chapter 9 cleared | Intermission before Fight! Hot-Blooded Fighters")


    def test_roster_events_match_their_rules(self):
        """The four rules the host checks (src/host/achievement_roster.hpp) fire exactly when the rules
        build_list.py keeps as their reference would, frame by frame (tests/native_achievement_roster.cpp)."""
        cc = shutil.which("clang") or shutil.which("cc") or shutil.which("gcc")
        cxx = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
        if not cc or not cxx:
            self.skipTest("no C/C++ compiler")
        with tempfile.TemporaryDirectory() as temporary:
            temporary = Path(temporary)
            reference = temporary / "reference.json"
            subprocess.run([sys.executable, str(ROOT / "tools/achievements/build_list.py"), "--reference", str(reference)],
                           check=True, capture_output=True)
            rules = json.loads(reference.read_text())
            names = ["rx_trio_saved", "ew_custom", "upgrades_all_15", "ew_custom_all"]
            self.assertEqual(sorted(rules), sorted(names))
            events = {a.get("event") for a in json.loads(LIST.read_text(encoding="utf-8"))["achievements"]}
            self.assertLessEqual(set(names), events)
            objects = temporary / "obj"
            objects.mkdir()
            sources = [*sorted((RC / "src/runtime").glob("*.c")), *sorted((RC / "src/util").glob("*.c"))]
            build = subprocess.run([cc, "-O1", "-DRC_DISABLE_LUA", "-I", str(RC / "include"), "-I", str(RC / "src"), "-c",
                                    *map(str, sources)], cwd=objects, capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            program = temporary / "native_achievement_roster"
            build = subprocess.run([cxx, "-std=c++17", "-O2", "-I", str(RC / "include"),
                                    str(ROOT / "tests/native_achievement_roster.cpp"), *map(str, sorted(objects.glob("*.o"))),
                                    "-o", str(program)], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            result = subprocess.run([str(program), *(rules[n] for n in names)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(" 0 mismatches", result.stdout)


if __name__ == "__main__":
    unittest.main()
