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
            "S14 cleared, all three": " [26 No One Left Behind]",
            "four stats at 15": "",
            "five stats at 15": " [36 Ugly Duckling]",
            "Wing Zero Custom": " [35 Endless Waltz]",
            "God Gundam H": " [29 Meikyo Shisui]",
            "four Customs": "",
            "five Customs": " [39 Operation Meteor]",
            "Roze, red Qubeley, Quess": " [40 Roze and the Zeron] [41 Red Qubeley] [42 Quess Comes Home]",
            "S49, Gato deployed": "",
            "S49 cleared with Gato": " [1 Sortie!] [24 Nightmare of Solomon]",
            "S137 end, Schwarz gone": "",
            "S137 end, Schwarz stays": " [25 The Shadow Lives]",
            "Love Love Tenkyoken settled, not played": "",
            "Shuffle Alliance misses": "",
            "Shuffle Alliance hits, the enemy stands": " [37 Combination Attack]",
            "an enemy deals 40,000": "",
            "29,999 damage": "",
            "Final Dynamic Special for 30,000": " [30 Overkill] [33 Final Dynamic Special]",
            "countered with Tenryu Mametsujin": " [34 Tenryu Mametsujin]",
            "Master Asia withdraws": "",
            "Master Asia shot down": " [28 Undefeated of the East]",
        }
        # The rivals are allies in the opening chapters: none of their four may fire there.
        for rival in ("Together from Here On", "Sigroon", "Time to Settle It", "A Partner from the Stars"):
            self.assertNotIn(rival, lines["Brad's opening chapters"])
        for scene, fired in expect.items():
            self.assertEqual(lines.get(scene), fired, scene)
        self.assertEqual(lines["presence"].strip(), "Ark | Chapter 9 cleared | Intermission before Fight! Hot-Blooded Fighters")


if __name__ == "__main__":
    unittest.main()
