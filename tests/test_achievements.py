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
            self.assertIn(a["points"], (5, 10, 25, 50))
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
            "S123 end, Ehrlich": " [25 Together from Here On]",
            "99 kills": " [63 Ace Bonus]",
            "title demo battle with New Z (guarded)": "",
            "intermission with New Z": " [51 Super Alloy New Z]",
            "final stage (OZ)": " [11 Screaming Space] [12 The Future in Our Hands] [13 Soldier of OZ] [67 Real Robot Front] {board 63}",
            "final stage (Manami, Complete Pacifism)": " [12 The Future in Our Hands] [15 Complete Pacifism] [68 Super Robot Spirit] {board 7}",
            "final stage again (Independence Army)": " [14 Freedom Fighters] {board 14}",
            "new game (Brad), Kurtz in the table": "",
            "S124 end, too few kills": "",
            "S124 end, Kurtz joins": " [27 Time to Settle It]",
            "S37, Rosamia in the table": "",
            "S41, Rosamia persuaded": " [34 Cyber Newtype]",
            "S104, Kyral deployed": "",
            "S104 cleared with Kyral": " [42 Mandala Gundam]",
            # The second set.
            "S14 cleared, two of the three": " [2 The Two Halves Meet] [16 Flux]",
            "S14 cleared, all three": " [56 No One Left Behind]",
            "19 kills, level 59": "",
            "20 kills, level 60": " [63 Ace Bonus] [64 Veteran]",
            "funds 2,999,999": "",
            "funds 3,000,000": " [65 War Chest]",
            "four stats at the limit": "",
            "five stats at the limit": " [59 Full Tune]",
            "five stats at 15": " [62 Ugly Duckling]",
            "Wing Zero Custom": " [60 Endless Waltz]",
            "four Customs": "",
            "five Customs": " [61 Operation Meteor]",
            "God Gundam H, Neue Ziel, red Qubeley": " [57 Red Qubeley] [58 Neue Ziel] [66 Meikyo Shisui]",
            "S49, Gato deployed": "",
            "S49 cleared with Gato": " [1 Sortie!] [5 House Divided] [54 Nightmare of Solomon]",
            "S137 end, Schwarz gone": "",
            "S137 end, Schwarz stays": " [55 The Shadow Lives]",
            "GAME OVER": " [69 Mission Failed]",
            "Love-Love Tenkyoken settled, not played": "",
            "Shuffle Alliance misses": "",
            "Shuffle Alliance hits": " [70 Combination Attack]",
            "an enemy deals 40,000": "",
            "Final Dynamic Special for 65,535": " [73 Final Dynamic Special] [75 Five Digits] [76 Counter Stop]",
            "countered with Tenryu Mametsujin": " [74 Tenryu Mametsujin]",
            "Master Asia withdraws": "",
            "Master Asia shot down": " [77 Undefeated of the East]",
        }
        # The rivals are allies in the opening chapters: none of their four may fire there.
        for rival in ("Together from Here On", "Sigroon", "Time to Settle It", "A Partner from the Stars"):
            self.assertNotIn(rival, lines["Brad's opening chapters"])
        for scene, fired in expect.items():
            self.assertEqual(lines.get(scene), fired, scene)
        self.assertIn("[49 Beyond 50%]", lines["clear S14 with the Psycoframe"])
        self.assertIn("[53 Ace of Aces]", lines["100 kills, 2 Haros"])
        self.assertEqual(lines["presence"].strip(), "Ark | Chapter 9 cleared | Intermission before Fight! Hot-Blooded Fighters")


if __name__ == "__main__":
    unittest.main()
