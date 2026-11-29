"""Re-importing Super Robot Wars Z's Hong Kong tables (tools/translation/import_srwz_hk.py).

No ROM: a small srwz-zh repository and a small set of our tables in temporary directories."""
import contextlib
import hashlib
import io
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

from srw64_native.zh_hant_hk import fires

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("import_srwz_hk", ROOT / "tools/translation/import_srwz_hk.py")
importer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(importer)

RULES = [{"group": "term", "sc": "数字", "tw": "數位", "hk": "數碼", "jp": ["デジタル"], "jp_not": ["デジタルカメラ"]}]
TAIWAN = [("アムロ", "阿姆羅"), ("アムロ・レイ", "阿姆羅·雷"), ("カミーユ", "卡繆"), ("シロー", "西羅"),
          ("デジタル通信", "數位通信"), ("デジタルカメラ", "數位相機"), ("ハマーン", "哈曼")]
TERMS = {"pilots": {"アムロ": "阿姆罗", "カミーユ": "卡缪", "シロー": "西罗", "ハマーン": "哈曼"},
         "pilot_full_names": {"アムロ・レイ": "阿姆罗·雷"},
         "weapons": {"デジタル通信": "数字通信", "デジタルカメラ": "数字相机"}}


def write(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False))


def git(repo: Path, *args: str) -> str:
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout.strip()


class Fixture:
    """Our tables (root) and a srwz-zh repository (srwz) with one commit."""

    def __init__(self, upstream_names, previous, rules=RULES):
        self.directory = tempfile.TemporaryDirectory()
        base = Path(self.directory.name)
        self.root, self.srwz = base / "srw64", base / "srwz-zh"
        write(self.root / "content/translation/zh-Hant/names.json",
              {"schema": "srw64.zh-hant-names.v1", "entries": [{"ja": ja, "zh_hant": tw, "group": "g"} for ja, tw in TAIWAN]})
        write(self.root / "content/locales/terms/zh-Hans.json", {"schema": "srw64.terms.v1", "locale": "zh-Hans", "sections": TERMS})
        write(self.root / "content/translation/zh-Hant-HK/regional.json",
              {"schema": "srw64.zh-hant-hk-regional.v1", "terms": [{"group": "srw64", "sc": "手柄", "tw": "手把", "hk": "手掣"}],
               "characters": {"裡": "裏"}})
        write(self.root / "content/translation/zh-Hant-HK/names.json", {"schema": "srw64.zh-hant-hk-names.v1", "entries": previous})
        self.srwz.mkdir()
        git(self.srwz, "init", "-q")
        self.commit_files(upstream_names, rules)

    def commit_files(self, upstream_names, rules=RULES):
        write(self.srwz / "config/zh-hant/regional-terms.json", {"rules": rules})
        write(self.srwz / "config/zh-hant/hk-characters.json", {"map": {"裡": "裏"}})
        write(self.srwz / "config/zh-hant/regional-names.json",
              {"names": [{"id": f"people/{ja}", "ja": [ja], "hk": {"to": hk}} for ja, hk in upstream_names.items()]})
        git(self.srwz, "add", "-A")
        git(self.srwz, "-c", "user.name=t", "-c", "user.email=t@example.com", "commit", "-q", "-m", "tables")
        return git(self.srwz, "rev-parse", "HEAD")

    def plan(self, rev="HEAD"):
        return importer.plan(self.root, importer.Upstream.read(self.srwz, rev), today="2026-11-29")

    def cleanup(self):
        self.directory.cleanup()


def row(ja, hk, basis="tw", **more):
    return {"ja": ja, "zh_hant": dict(TAIWAN)[ja], "group": "g", **more, "zh_hant_hk": hk, "basis": basis}


class ReimportTests(unittest.TestCase):
    def setUp(self):
        previous = [row("アムロ", "阿姆羅", checked="2026-11-27"),
                    row("アムロ・レイ", "阿姆羅·雷", checked="2026-11-27", note="looked into"),
                    row("カミーユ", "卡繆", checked="2026-11-27"),
                    row("シロー", "斯羅", "hk_release", checked="2026-11-27", source="a release"),
                    row("デジタル通信", "數位通信"), row("デジタルカメラ", "數位相機"),
                    row("ハマーン", "哈曼")]
        # Super Robot Wars Z now names アムロ (Hong Kong's 阿寶) and シロー.
        self.fixture = Fixture({"アムロ": "阿寶", "シロー": "志郎"}, previous)
        self.result = self.fixture.plan()
        self.rows = {entry["ja"]: entry for entry in self.result["names"]["entries"]}
        self.kinds = {kind: {item["ja"] for item in items} for kind, items in self.result["report"].items()}

    def tearDown(self):
        self.fixture.cleanup()

    def test_a_checked_row_with_a_new_name_waits_for_review(self):
        # アムロ・レイ takes 阿寶 from アムロ: its 2026-11-27 check was of 阿姆羅·雷, not of this.
        for ja, was, now in (("アムロ", "阿姆羅", "阿寶"), ("アムロ・レイ", "阿姆羅·雷", "阿寶·雷")):
            entry = self.rows[ja]
            self.assertEqual(entry["zh_hant_hk"], now)
            self.assertNotIn("checked", entry)
            self.assertNotIn("note", entry)
            self.assertEqual(entry["review"]["was"], was)
            self.assertEqual(entry["review"]["checked"], "2026-11-27")
        self.assertEqual(self.rows["アムロ・レイ"]["review"]["note"], "looked into")
        self.assertEqual(self.kinds["review"], {"アムロ", "アムロ・レイ"})

    def test_an_unchanged_checked_row_keeps_its_check(self):
        self.assertEqual(self.rows["カミーユ"]["checked"], "2026-11-27")
        self.assertNotIn("review", self.rows["カミーユ"])
        self.assertIn("カミーユ", self.kinds["unchanged"])
        # The file's key order stays, so a re-import changes only what changed.
        self.assertEqual(list(self.rows["カミーユ"]), ["ja", "zh_hant", "group", "checked", "zh_hant_hk", "basis"])

    def test_a_kept_row_is_a_conflict_not_overwritten(self):
        self.assertEqual(self.rows["シロー"]["zh_hant_hk"], "斯羅")
        self.assertEqual(self.rows["シロー"]["basis"], "hk_release")
        conflict, = self.result["report"]["conflict"]
        self.assertEqual((conflict["ja"], conflict["ours"], conflict["theirs"]), ("シロー", "斯羅", "志郎"))

    def test_the_rules_need_their_japanese_and_none_of_jp_not(self):
        self.assertEqual(self.rows["デジタル通信"]["zh_hant_hk"], "數碼通信")
        self.assertEqual(self.rows["デジタルカメラ"]["zh_hant_hk"], "數位相機")
        # A row nobody looked into takes its new name as is.
        self.assertEqual(self.kinds["derived"], {"デジタル通信"})
        self.assertNotIn("review", self.rows["デジタル通信"])
        # The same test as the converter's.
        self.assertTrue(fires(RULES[0], "デジタル通信"))
        self.assertFalse(fires(RULES[0], "デジタルカメラ"))

    def test_a_preview_writes_nothing(self):
        path = self.fixture.root / "content/translation/zh-Hant-HK/names.json"
        before = path.read_bytes()
        self.fixture.plan()
        self.assertEqual(path.read_bytes(), before)

    def test_our_rules_stay(self):
        self.assertIn({"group": "srw64", "sc": "手柄", "tw": "手把", "hk": "手掣"}, self.result["regional"]["terms"])


class SourceTests(unittest.TestCase):
    def test_the_commit_is_read_not_the_working_tree(self):
        fixture = Fixture({"アムロ": "阿寶"}, [])
        try:
            commit = git(fixture.srwz, "rev-parse", "HEAD")
            committed = (fixture.srwz / importer.FILES[2]).read_bytes()
            write(fixture.srwz / importer.FILES[2], {"names": [{"id": "people/アムロ", "ja": ["アムロ"], "hk": {"to": "未提交"}}]})
            result = fixture.plan()
            self.assertEqual(result["source"]["commit"], commit)
            self.assertEqual(result["source"]["files"][importer.FILES[2]], hashlib.sha256(committed).hexdigest())
            self.assertEqual(result["worktree_differs"], [importer.FILES[2]])
            rows = {entry["ja"]: entry["zh_hant_hk"] for entry in result["names"]["entries"]}
            self.assertEqual(rows["アムロ"], "阿寶")
        finally:
            fixture.cleanup()

    def test_an_older_commit_by_rev(self):
        fixture = Fixture({"アムロ": "阿寶"}, [])
        try:
            first = git(fixture.srwz, "rev-parse", "HEAD")
            fixture.commit_files({"アムロ": "亞寶"})
            rows = {entry["ja"]: entry["zh_hant_hk"] for entry in fixture.plan(first)["names"]["entries"]}
            self.assertEqual(rows["アムロ"], "阿寶")
            self.assertEqual(fixture.plan(first)["source"]["commit"], first)
        finally:
            fixture.cleanup()


class ReviewTests(unittest.TestCase):
    def test_back_to_the_checked_name_restores_the_check(self):
        waiting = row("カミーユ", "卡謬", review={"was": "卡繆", "was_basis": "tw", "checked": "2026-11-27"})
        fixture = Fixture({}, [waiting])
        try:
            entry = next(e for e in fixture.plan()["names"]["entries"] if e["ja"] == "カミーユ")
            self.assertEqual((entry["zh_hant_hk"], entry.get("checked")), ("卡繆", "2026-11-27"))
            self.assertNotIn("review", entry)
        finally:
            fixture.cleanup()

    def test_a_pending_review_stays_until_looked_at(self):
        # Still 阿寶 after a second import: the review of 2026-11-27's 阿姆羅 stays.
        waiting = row("アムロ", "阿寶", "srwz", source="people/アムロ", review={"was": "阿姆羅", "was_basis": "tw", "checked": "2026-11-27"})
        fixture = Fixture({"アムロ": "阿寶"}, [waiting])
        try:
            entry = next(e for e in fixture.plan()["names"]["entries"] if e["ja"] == "アムロ")
            self.assertEqual(entry["review"]["was"], "阿姆羅")
            self.assertNotIn("checked", entry)
        finally:
            fixture.cleanup()

    def test_a_kept_row_that_would_be_lost_is_reported(self):
        gone = {"ja": "ジュドー", "zh_hant": "捷度", "group": "g", "zh_hant_hk": "捷度", "basis": "decided"}
        fixture = Fixture({}, [gone])
        try:
            lost, = fixture.plan()["report"]["lost"]
            self.assertEqual((lost["ja"], lost["basis"]), ("ジュドー", "decided"))
        finally:
            fixture.cleanup()


class WriteTests(unittest.TestCase):
    def test_write_only_when_asked_and_never_losing_a_kept_row(self):
        gone = {"ja": "ジュドー", "zh_hant": "捷度", "group": "g", "zh_hant_hk": "捷度", "basis": "decided"}
        fixture = Fixture({"アムロ": "阿寶"}, [gone])
        path = fixture.root / "content/translation/zh-Hant-HK/names.json"
        try:
            before = path.read_bytes()
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(importer.main(["--srwz", str(fixture.srwz)], fixture.root), 0)
                self.assertEqual(path.read_bytes(), before)
                self.assertEqual(importer.main(["--srwz", str(fixture.srwz), "--write"], fixture.root), 1)
                self.assertEqual(path.read_bytes(), before)
                self.assertEqual(importer.main(["--srwz", str(fixture.srwz), "--write", "--allow-lost"], fixture.root), 0)
            written = json.loads(path.read_text())
            self.assertEqual(written["source"]["commit"], git(fixture.srwz, "rev-parse", "HEAD"))
            self.assertEqual({e["ja"]: e["zh_hant_hk"] for e in written["entries"]}["アムロ"], "阿寶")
        finally:
            fixture.cleanup()


if __name__ == "__main__":
    unittest.main()
