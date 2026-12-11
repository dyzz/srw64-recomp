"""tools/mods/validate.py: the host's manifest and archive rules (the cases shared with
tests/native_mod_library.cpp) and the submission rules of docs/design/mod-packages.md §13.4."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def load():
    spec = importlib.util.spec_from_file_location("validate", ROOT / "tools/mods/validate.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules["validate"] = module   # dataclasses resolve the module's annotations through sys.modules
    spec.loader.exec_module(module)
    return module


validate = load()


def manifest(id="a.b", version="1.0.0", **extra):
    m = {"schema": "srw64.mod.v1", "id": id, "version": version, "name": {"en": id}, "license": "CC-BY-NC-4.0"}
    m.update(extra)
    return m


class ManifestFixtureTests(unittest.TestCase):
    """The cases both the host and this tool must agree on."""

    def test_shared_cases(self):
        cases = json.loads((ROOT / "tests/mods/manifests.json").read_text(encoding="utf-8"))["cases"]
        self.assertGreaterEqual(len(cases), 10)
        for case in cases:
            m, problem = validate.parse_manifest(case["manifest"])
            self.assertEqual(problem.code if problem else "", case["problem"], case["case"])
            self.assertEqual(m is None, bool(case["problem"]), case["case"])

    def test_versions_and_requirements(self):
        self.assertEqual(validate.parse_version("1.2.3"), (1, 2, 3))
        self.assertEqual(validate.parse_version("2"), (2, 0, 0))
        for bad in ("1.x", "", "1.2.3.4", "1234567", "-1", "1."):
            self.assertIsNone(validate.parse_version(bad), bad)
        self.assertTrue(validate.satisfies((1, 2, 0), ">=1.0 <2"))
        self.assertFalse(validate.satisfies((2, 0, 0), ">=1.0 <2"))
        self.assertTrue(validate.satisfies((0, 1, 0), "*"))
        self.assertTrue(validate.valid_requirement("=1.2.3"))
        # The game's fix releases have a fourth number, which a requirement may name.
        self.assertTrue(validate.valid_requirement(">=0.5.4.1"))
        self.assertTrue(validate.satisfies((0, 5, 4, 1), ">=0.5.4.1"))
        self.assertFalse(validate.satisfies((0, 5, 4), ">=0.5.4.1"))
        self.assertFalse(validate.satisfies((0, 5, 4, 1), ">=0.5.5"))
        self.assertEqual(validate.version_text((0, 5, 4, 1)), "0.5.4.1")
        self.assertEqual(validate.version_text((1, 2, 0)), "1.2.0")
        for bad in ("~1.0", "", ">= 1", ">=0.5.4.1.2"):
            self.assertFalse(validate.valid_requirement(bad), bad)

    def test_safe_entries(self):
        self.assertEqual(validate.safe_entry("audio/music/7.ogg"), "audio/music/7.ogg")
        self.assertEqual(validate.safe_entry("./mod.json"), "mod.json")
        for bad in ("../evil", "/etc/x", "a/../../b", "C:/x", "a\\..\\b", ""):
            self.assertIsNone(validate.safe_entry(bad), bad)


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def zip(self, name, files, prefix=""):
        path = self.dir / name
        with zipfile.ZipFile(path, "w") as z:
            for entry, data in files.items():
                z.writestr(prefix + entry, data if isinstance(data, bytes) else data.encode("utf-8"))
        return path

    def good_files(self, **extra):
        return {"mod.json": json.dumps(manifest(**extra)), "audio/music/7.ogg": b"OggS", "art/portraits/1.png": b"\x89PNG"}

    def codes(self, path, **kw):
        problems, summary = validate.check(path, **kw)
        return [p.code for p in problems], summary

    def test_a_good_package_passes_with_its_summary(self):
        path = self.zip("a.b-1.0.0.srw64mod", self.good_files())
        codes, summary = self.codes(path)
        self.assertEqual(codes, [])
        self.assertEqual((summary["id"], summary["version"], summary["license"]), ("a.b", "1.0.0", "CC-BY-NC-4.0"))
        self.assertEqual(summary["contents"], ["art", "audio"])
        self.assertEqual(summary["file"], "a.b-1.0.0.srw64mod")
        self.assertEqual(summary["sha256"], validate.sha256_of(path))

    def test_names_file_follows_the_host(self):
        files = self.good_files()
        files["dialogue/names.json"] = json.dumps({"schema": "srw64.mod-names.v1", "unit": {"zh-Hans": "疾风"},
            "heroes": {"super-male": {"hero": {"zh-Hans": {"name": "龙", "surname": "天野"}}}}}).encode()
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        for bad, why in [({"unit": {"fr": "Gale"}}, "未知语言"), ({"unit": {"en": "x" * 25}}, "最多 24"),
                         ({"heroes": {"super-male": {"hero": {"en": {"surname": "A"}}}}}, "缺少 name"),
                         ({"heroes": {"super-male": {"hero": {"en": {"name": "{HeroNick}"}}}}}, "< > { }")]:
            self.assertIn(why, validate.names_problem(bad))
        files["dialogue/names.json"] = b"{"
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["names"])

    def test_language_folders_follow_the_host(self):
        files = self.good_files()
        files["dialogue/fr/language.json"] = json.dumps({"schema": "srw64.language.v1", "locale": "fr", "name": "Français",
                                                          "fallback": "en", "fonts": {"text": ["fonts/f.ttf"]}}).encode()
        files["dialogue/fr/fonts/f.ttf"] = b"font"
        files["dialogue/fr/terms.json"] = json.dumps({"schema": "srw64.language-terms.v1", "ui": {"hello": "Salut"},
                                                       "entries": {"base:t00_00000": {"text": "Plaine<END>", "ja": "平原<END>"}}}).encode()
        files["dialogue/fr/story/scene-0001.txt"] = b""
        files["dialogue/en/terms.json"] = json.dumps({"schema": "srw64.language-terms.v1", "ui": {"hello": "Hi"}}).encode()
        # Korean is ours: a package's ko/ lies over it as en/ does.
        files["dialogue/ko/terms.json"] = json.dumps({"schema": "srw64.language-terms.v1", "ui": {"hello": "안녕"}}).encode()
        files["dialogue/names.json"] = json.dumps({"schema": "srw64.mod-names.v1", "unit": {"fr": "Rafale", "ko": "질풍"}}).encode()
        codes, summary = self.codes(self.zip("a.b-1.0.0.srw64mod", files))
        self.assertEqual(codes, [])
        self.assertEqual(summary["languages"], ["fr"])
        # The Korean demo package of 0.5.3 declares ko: still a good package.
        demo = dict(files)
        demo["dialogue/ko/language.json"] = json.dumps({"schema": "srw64.language.v1", "locale": "ko", "name": "한국어", "fallback": "en"}).encode()
        codes, summary = self.codes(self.zip("a.b-1.0.0.srw64mod", demo))
        self.assertEqual((codes, summary["languages"]), ([], ["fr", "ko"]))
        for path, data, why in [
                ("dialogue/pt/a.txt", b"", "要有 language.json"),
                ("dialogue/ja/language.json", b"{}", "内置语言不用声明"),
                ("dialogue/de/language.json", json.dumps({"schema": "srw64.language.v1", "locale": "de", "name": "Deutsch", "fallback": "fr"}).encode(), "fallback"),
                ("dialogue/de/language.json", json.dumps({"schema": "srw64.language.v1", "locale": "de", "name": "Deutsch", "fallback": "ko"}).encode(), "fallback"),
                ("dialogue/es/language.json", json.dumps({"schema": "srw64.language.v1", "locale": "es", "name": "Español", "fonts": {"text": ["fonts/no.ttf"]}}).encode(), "没有这个文件"),
                ("dialogue/it/language.json", json.dumps({"schema": "srw64.language.v1", "locale": "IT", "name": "Italiano"}).encode(), "locale 要和文件夹名一样"),
                ("dialogue/fr/terms.json", json.dumps({"schema": "srw64.language-terms.v1", "entries": {"base:t00_05644": "x<END>"}}).encode(), "台词写进 .txt"),
                ("dialogue/fr/terms.json", json.dumps({"schema": "srw64.language-terms.v1", "entries": {"base:t00_00000": "Plaine"}}).encode(), "<END>"),
                ("art/k.ttf", b"font", "")]:
            bad = dict(files)
            bad[path] = data
            problems, _ = validate.check(self.zip("a.b-1.0.0.srw64mod", bad))
            self.assertTrue(problems, path)
            self.assertTrue(any(why in p.detail for p in problems), (path, [tuple(p) for p in problems]))
        # A language the package does not add is still unknown to its names file.
        self.assertIn("未知语言", validate.names_problem({"unit": {"fr": "Rafale"}}))
        self.assertEqual(validate.names_problem({"unit": {"fr": "Rafale"}}, ("fr",)), "")
        self.assertEqual(validate.names_problem({"unit": {"ko": "질풍"}}), "")
        self.assertEqual(validate.names_problem({"models": {"@final": {"ja": "FDG-01", "en": "FDG-01"}}}), "")
        self.assertIn("@名字", validate.names_problem({"models": {"224": {"ja": "X"}}}))
        self.assertIn("非空", validate.names_problem({"models": {"@final": {"ja": ""}}}))

    def test_data_files_follow_the_host(self):
        files = self.good_files()
        files["data/units.json"] = json.dumps({"184": {"hp": 5200, "abilities": ["i_field"], "size": "L", "terrain": {"sea": "A"},
                                                        "move_types": ["land", "air"], "swap_class": 2, "funds": 9000, "exp": 120}}).encode()
        files["data/pilots.json"] = json.dumps({"133": {"melee": 160, "skills": {"newtype": [1, 5], "parry": None}, "spirits": [["focus", 1], ["soul", 30]]}}).encode()
        files["data/weapons.json"] = json.dumps({"731": {"power": 3600, "ammo": -1}}).encode()
        files["data/spirits.json"] = json.dumps({"valor": 30, "soul": 0}).encode()
        files["art/portraits/133.png"] = b"png"
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        for name, bad, why in [("units.json", {"184": {"hp": 0}}, "超出范围"), ("units.json", {"184": {"abilities": ["transform"]}}, "abilities"),
                               ("units.json", {"184": {"move_types": []}}, "非空"), ("units.json", {"184": {"move_types": ["fly"]}}, "underground"),
                               ("units.json", {"184": {"swap_class": 9}}, "超出范围"), ("units.json", {"184": {"exp": 256}}, "超出范围"),
                               ("weapons.json", {"731": {"power": 3650}}, "100 的倍数"), ("weapons.json", {"731": {"range_min": 5, "range_max": 3}}, "range_min"),
                               ("pilots.json", {"133": {"skills": {"newtype": [1], "esp": [2]}}}, "只能有一个"),
                               ("pilots.json", {"133": {"spirits": [["focus", 5], ["soul", 1]]}}, "从小到大"), ("units.json", {"363": {}}, "编号")]:
            self.assertIn(why, validate.data_problem(name, bad))
        self.assertIn("未知精神", validate.spirits_problem({"zeal": 5}))
        self.assertIn("0–255", validate.spirits_problem({"valor": 256}))
        self.assertIn("0–255", validate.spirits_problem({"valor": True}))
        self.assertIn("顶层", validate.spirits_problem([30]))
        self.assertIn("weapons", validate.names_problem({"weapons": {"1329": {"en": "X"}}}))
        files["art/portraits/Amuro.png"] = b"png"
        files["data/parts.json"] = b"{}"
        self.assertEqual(sorted(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0]), ["data", "portrait"])

    def test_new_units(self):
        files = self.good_files()
        files["data/new_units.json"] = json.dumps({
            "schema": "srw64.new-units.v2",
            "units": {"final": {"copy": 224, "pose": [2324, 1724, 2016], "icon": 978, "weapons": [870, "@kougaken"], "inherits_from": 224, "work": 21,
                                "crew": [40, "@masato", "other@miku", 43]}},
            "weapons": {"kougaken": {"copy": 874, "inherits_from": 874, "animation": {"copy": 874}},
                        "cannon": {"copy": 875, "animation": {"camera": 1, "hit": 59, "action": 84, "defender": 125, "sounds": [219],
                                                              "actors": [{"scene": "@pose", "h4": 1, "h5": 255, "behavior": 359}]}}},
            "scenes": {"pose": [2560, 1716, 2118]}}).encode()
        files["data/units.json"] = json.dumps({"@final": {"hp": 8000}}).encode()
        files["dialogue/names.json"] = json.dumps({"schema": "srw64.mod-names.v1", "units": {"@final": {"en": "Final"}}}).encode()
        files["art/icons/@final.png"] = b"\x89PNG\r\n\x1a\n" + b"\0\0\0\rIHDR" + (32).to_bytes(4, "big") * 2 + b"\0" * 8
        files["art/icons.json"] = json.dumps({"schema": "srw64.icons.v1", "facing": {"@final": "left"}}).encode()
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        base = {"schema": "srw64.new-units.v2"}
        for bad, why in [({"units": {"Final": {"copy": 1, "weapons": [1]}}}, "小写"), ({"weapons": {"x": {"copy": "cannon"}}}, "copy"),
                         ({"scenes": {"p": [1, 2]}}, "三个资源号"), ({"units": {"u": {"copy": 360, "weapons": [1]}}}, "0–353"),
                         ({"weapons": {"w": {"copy": 1, "animation": {"camera": 1, "hit": 1, "action": 1, "defender": 1, "actors": [{"scene": 1, "behavior": 2}]}}}}, "behavior"),
                         ({"weapons": {"w": {"copy": 1, "animation": {"camera": 1, "hit": 1, "action": 1, "defender": 1, "actors": [{"scene": "pose", "behavior": 3}]}}}}, "@场景名"),
                         ({"units": {"u": {"copy": 1, "weapons": []}}}, "weapons"), ({"extra": {}}, "未知分区"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "crew": []}}}, "crew"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "work": 25}}}, "work"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "crew": [1, 2, 3, 4, 5, 6]}}}, "crew"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "crew": [361]}}}, "0–360"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "crew": ["masato"]}}}, "@名字"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "combine": {"parts": [219]}}}}, "combine"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "combine": {"parts": [219, 228], "over": ["@x"]}}}}, "over"),
                         ({"units": {"u": {"copy": 1, "weapons": [1], "combine": {"parts": [219, 228]}}}}, "219")]:
            self.assertIn(why, validate.new_units_problem({**base, **bad}))
        self.assertIn("schema", validate.new_units_problem({"schema": "srw64.new-units.v1", "units": {}}))
        # The flame behind it: an original unit's, or false; not one drawn from art of its own.
        for flame, why in [(None, ""), (100, ""), (False, ""), (True, "flame"), (354, "flame"), ("@u", "flame"), (245, "自己的图")]:
            unit = {"copy": 1, "weapons": [1], **({} if flame is None else {"flame": flame})}
            got = validate.new_units_problem({**base, "units": {"u": unit}})
            self.assertIn(why, got) if why else self.assertEqual(got, "")
        # A combination attack: two to five units, one component weapon each.
        combo = {"weapons": {"duo": {"copy": 1219, "combination": {"units": ["@z", 228], "parts": [198, 899], "multiplier": 1.5}}},
                 "units": {"z": {"copy": 48, "weapons": [193, "@duo"]}}}
        self.assertEqual(validate.new_units_problem({**base, **combo}), "")
        for change, why in [({"units": ["@z"]}, "units"), ({"parts": [198]}, "parts"), ({"multiplier": 9}, "multiplier"),
                            ({"pilots": [[]]}, "pilots"), ({"leader": 1}, "combination")]:
            bad = json.loads(json.dumps(combo))
            bad["weapons"]["duo"]["combination"].update(change)
            self.assertIn(why, validate.new_units_problem({**base, **bad}))
        # Form families: other new units of the same file, each in one family.
        zeta = {"z": {"copy": 48, "weapons": [193], "forms": ["@wr"]}, "wr": {"copy": 49, "weapons": [199]}}
        self.assertEqual(validate.new_units_problem({**base, "units": zeta}), "")
        for forms, why in [(["@missing"], "forms"), ([49], "forms"), (["@wr", "@wr"], "forms"), (["@z"], "forms"), ([], "forms")]:
            self.assertIn(why, validate.new_units_problem({**base, "units": {**zeta, "z": {**zeta["z"], "forms": forms}}}))
        self.assertIn("一个变形族", validate.new_units_problem({**base, "units": {**zeta, "wr": {**zeta["wr"], "forms": ["@z"]}}}))
        # New characters (docs/design/unit-mod-kit.md §5.4).
        self.assertEqual(validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "voice": 4, "portrait": [3000, 3001]}}}), "")
        for bad, why in [({"pilots": {"Hero": {"copy": 133}}}, "小写"), ({"pilots": {"hero": {"copy": 360}}}, "copy"),
                         ({"pilots": {"hero": {"copy": 133, "voice": -1}}}, "voice"), ({"pilots": {"hero": {"copy": 133, "portrait": [1]}}}, "portrait"),
                         ({"pilots": {"hero": {"copy": 133, "name": "x"}}}, "未知字段")]:
            self.assertIn(why, validate.new_units_problem({**base, **bad}))
        self.assertEqual(validate.data_problem("pilots.json", {"@hero": {"melee": 200}}), "")
        self.assertEqual(validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "love": [{"with": 166, "mutual": True}], "combo_as": 133}}}), "")
        self.assertIn("love", validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "love": [{"partner": 166}]}}}))
        self.assertIn("combo_as", validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "combo_as": 360}}}))
        self.assertEqual(validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "portrait": {"image": "art/h.png", "hd": "art/h-hd.png"}}}}), "")
        self.assertIn("portrait", validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "portrait": {"hd": "art/h.png"}}}}))
        self.assertIn("没有", validate.new_units_problem({**base, "pilots": {"hero": {"copy": 133, "portrait": {"image": "art/h.png"}}}}, set()))
        self.assertEqual(validate.names_problem({"pilots": {"@hero": {"ja": {"name": "ヒーロー"}}}}), "")
        self.assertIn("@名字", validate.data_problem("units.json", {"final": {"hp": 1}}))

    def test_battle_voices(self):
        files = self.good_files()
        files["audio/voice/battle/5813.ogg"] = b"OggS"
        files["audio/voice/battle/17346.ogg"] = b"OggS"
        files["audio/voice.json"] = json.dumps({"schema": "srw64.voice.v1", "gain": -3.5, "delay": 150}).encode()
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        self.assertIn("记录号", validate.voice_problem("battle/5798.ogg"))
        self.assertIn("记录号", validate.voice_problem("battle/05813.ogg"))
        self.assertIsNone(validate.voice_problem("battle/5799.ogg"))
        self.assertIn("Ogg", validate.voice_problem("battle/5813.mp3"))
        self.assertIn("audio/voice/battle", validate.voice_problem("story/100.ogg"))
        self.assertIn("gain", validate.voice_settings_problem({"schema": "srw64.voice.v1", "gain": 20}))
        self.assertIn("delay", validate.voice_settings_problem({"schema": "srw64.voice.v1", "delay": 1.5}))
        self.assertIn("mute", validate.voice_settings_problem({"schema": "srw64.voice.v1", "mute": True}))
        files["audio/voice/battle/99999.ogg"] = b"OggS"
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["voice"])

    def test_music(self):
        # Replacements by song number, a package's own songs by name (src/host/music.hpp), and
        # music.json naming them and its new characters and units.
        self.assertIsNone(validate.music_file_problem("7.ogg"))
        self.assertIsNone(validate.music_file_problem("kai-theme.ogg"))
        self.assertIn("1–255", validate.music_file_problem("300.ogg"))
        self.assertIn("小写", validate.music_file_problem("Kai.ogg"))
        self.assertIn(".ogg", validate.music_file_problem("kai.mp3"))
        settings = {"schema": "srw64.music.v1", "tracks": {"7": {"gain": -2}, "@kai-theme": {"loop": [0, 10]}},
                    "battle": {"pilot": {"@kai": "@kai-theme", "36": 7}, "unit": {"@final": 21, "other@x": 3}}}
        ok = lambda d: validate.music_settings_problem(d, {"kai-theme"}, {"kai"}, {"final"})
        self.assertEqual(ok(settings), "")
        self.assertIn("audio/music/gone.ogg", ok({**settings, "tracks": {"@gone": {}}}))
        self.assertIn("新人物", ok({**settings, "battle": {"pilot": {"@nobody": 7}}}))
        self.assertIn("歌号", ok({**settings, "battle": {"unit": {"@final": 0}}}))
        files = self.good_files()
        files["audio/music/kai-theme.ogg"] = b"OggS"
        files["audio/music.json"] = json.dumps({"schema": "srw64.music.v1", "tracks": {"@kai-theme": {"gain": -3}}}).encode()
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        files["audio/music/Bad.ogg"] = b"OggS"
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["music"])

    def test_battle_quotes(self):
        # A new character's own lines (src/host/mod_quotes.hpp); a voice file a line names may
        # have any name in audio/voice/battle/.
        quotes = {"schema": "srw64.battle-quotes.v1", "pilots": {"@hero": {
            "attack": [{"ja": "「行くぞ!」", "zh-Hans": "「上了！」", "voice": "hero-attack.ogg"}],
            "special": [{"weapon": "@cannon", "lines": [{"ja": "「必殺!」"}]},
                        {"opponent": 4, "situation": "evade", "lines": [{"ja": "「ドモンか」"}]}]}}}
        files = self.good_files()
        files["dialogue/battle_quotes.json"] = json.dumps(quotes).encode()
        files["audio/voice/battle/hero-attack.ogg"] = b"OggS"
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        del files["audio/voice/battle/hero-attack.ogg"]
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["quotes"])
        files["audio/voice/battle/other.ogg"] = b"OggS"
        self.assertIn("voice", self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0])

        def problem(change):
            document = json.loads(json.dumps(quotes))
            change(document["pilots"]["@hero"])
            return validate.battle_quotes_problem(document)[0]
        self.assertEqual(problem(lambda p: None), "")
        self.assertIn("ja", problem(lambda p: p["attack"][0].pop("ja")))
        self.assertIn("42", problem(lambda p: p["attack"][0].update(ja="あ" * 43)))
        self.assertIn("taunt", problem(lambda p: p.update(taunt=[{"ja": "「あ」"}])))
        self.assertIn("weapon 和 opponent", problem(lambda p: p["special"][0].update(opponent=4)))
        self.assertIn("situation", problem(lambda p: p["special"][0].update(situation="evade")))
        self.assertIn("voice", problem(lambda p: p["attack"][0].update(voice="../x.ogg")))
        self.assertIn("新人物", validate.battle_quotes_problem({"schema": "srw64.battle-quotes.v1", "pilots": {"4": {}}})[0])

    def test_map_icons(self):
        def png(width, height):
            return b"\x89PNG\r\n\x1a\n" + b"\0\0\0\rIHDR" + width.to_bytes(4, "big") + height.to_bytes(4, "big") + b"\x08\x06\0\0\0"
        files = self.good_files()
        files["art/icons/184.png"] = png(128, 128)
        files["art/icons/0.png"] = png(16, 16)
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        self.assertIn("机体号", validate.icon_problem("363.png", png(16, 16)))
        self.assertIn("机体号", validate.icon_problem("055.png", png(16, 16)))
        self.assertIn("96×96", validate.icon_problem("55.png", png(96, 96)))
        self.assertIn("不是 PNG", validate.icon_problem("55.png", b"GIF89a"))
        files["art/icons.json"] = json.dumps({"schema": "srw64.icons.v1", "facing": {"184": "left", "0": "front"}}).encode()
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        self.assertIn("left、right", validate.icon_facing_problem({"schema": "srw64.icons.v1", "facing": {"55": "up"}}))
        self.assertIn("机体号", validate.icon_facing_problem({"schema": "srw64.icons.v1", "facing": {"400": "left"}}))
        self.assertIn("schema", validate.icon_facing_problem({"facing": {}}))
        files["art/icons/55.png"] = png(64, 32)
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["icon"])

    def test_deflated_pictures_and_sound_only_warn(self):
        # The game reads the file in place (mod_library.hpp ArchiveFiles); stored media read faster.
        path = self.zip("a.b-1.0.0.srw64mod", self.good_files())   # zipfile's default: stored
        self.assertNotIn("warnings", self.codes(path)[1])
        path = self.dir / "a.b-1.0.0.srw64mod"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for entry, data in self.good_files().items():
                z.writestr(entry, data)
        codes, summary = self.codes(path)
        self.assertEqual(codes, [])
        self.assertEqual(len(summary["warnings"]), 1)
        self.assertIn("2 picture or sound", summary["warnings"][0])

    def test_everything_inside_one_top_folder_and_junk(self):
        files = {"a.b/" + name: data for name, data in self.good_files().items()}
        files["__MACOSX/a.b/._mod.json"] = b"junk"
        files["a.b/audio/.DS_Store"] = b"junk"
        path = self.zip("a.b-1.0.0.srw64mod", files)
        self.assertEqual(self.codes(path)[0], [])

    def test_a_folder_package(self):
        folder = self.dir / "a.b"
        (folder / "audio" / "music").mkdir(parents=True)
        (folder / "mod.json").write_text(json.dumps(manifest()), encoding="utf-8")
        (folder / "audio" / "music" / "7.ogg").write_bytes(b"OggS")
        codes, summary = self.codes(folder)
        self.assertEqual(codes, [])
        self.assertNotIn("sha256", summary)

    def test_the_hosts_refusals_come_first(self):
        self.assertEqual(self.codes(self.zip("x.srw64mod", {"audio/music/7.ogg": b""}))[0], ["no_manifest"])
        self.assertEqual(self.codes(self.zip("x.srw64mod", {"mod.json": "{", "a.txt": ""}))[0], ["manifest"])
        self.assertEqual(self.codes(self.zip("x.srw64mod", {"mod.json": json.dumps(manifest(colour="red"))}))[0], ["field"])
        self.assertEqual(self.codes(self.zip("x.srw64mod", {"mod.json": json.dumps(manifest()), "../evil.txt": ""}))[0], ["archive_path"])
        (self.dir / "not.srw64mod").write_bytes(b"not a zip")
        self.assertEqual(self.codes(self.dir / "not.srw64mod")[0], ["archive"])
        self.assertEqual(self.codes(self.zip("x.srw64mod", {"mod.json": json.dumps(manifest(license="Mine"))}))[0], ["license"])

    def test_host_only_stops_at_the_hosts_rules(self):
        m = manifest(); del m["license"]
        path = self.zip("wrong-name.zip", {"mod.json": json.dumps(m), "readme.pdf": b""})
        self.assertEqual(self.codes(path, host_only=True)[0], [])
        self.assertEqual(sorted(self.codes(path)[0]), ["empty", "filename", "layout", "license_missing"])

    def test_submission_rules(self):
        m = manifest(); del m["license"]
        files = self.good_files()
        files["mod.json"] = json.dumps(m)
        files["readme.pdf"] = b""
        files["extras/x.txt"] = b""
        files["art/thing.exe"] = b""
        codes, _ = self.codes(self.zip("a.b-1.0.0.srw64mod", files))
        self.assertEqual(sorted(codes), ["file_type", "layout", "layout", "license_missing"])
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files), require_license=True)[0].count("license_missing"), 1)
        self.assertNotIn("license_missing", self.codes(self.zip("a.b-1.0.0.srw64mod", files), require_license=False)[0])
        self.assertEqual(self.codes(self.zip("a.b-1.0.srw64mod", self.good_files()))[0], ["filename"])
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", self.good_files()), max_bytes=10)[0], ["too_large"])

    def test_original_data_is_refused(self):
        path = self.zip("a.b-1.0.0.srw64mod", self.good_files())
        import hashlib
        hashes = {hashlib.sha256(b"\x89PNG").hexdigest()}
        self.assertEqual(self.codes(path, original_hashes=hashes)[0], ["original"])
        (self.dir / "hashes.txt").write_text("# exported originals\n" + hashlib.sha256(b"OggS").hexdigest() + "  art/portraits/x.png\n", encoding="utf-8")
        self.assertEqual(self.codes(path, original_hashes=validate.load_original_hashes(self.dir / "hashes.txt"))[0], ["original"])

    def test_against_the_index_and_owners(self):
        index = {"schema": "srw64.mods-index.v1", "packages": [{"id": "a.b", "version": "1.0.0"}, {"id": "c.d", "version": "2.0.0"}]}
        same = self.zip("a.b-1.0.0.srw64mod", self.good_files())
        self.assertEqual(self.codes(same, index=index)[0], ["not_newer"])
        newer = self.zip("a.b-1.1.0.srw64mod", self.good_files(version="1.1.0", requires={"c.d": ">=2", "e.f": "*"}))
        self.assertEqual(self.codes(newer, index=index)[0], ["missing"])
        self.assertEqual(self.codes(newer, index=index, also_listed=("e.f",))[0], [])
        owners = {"a": "github:someone"}
        self.assertEqual(self.codes(newer, owners=owners, owner="github:someone")[0], [])
        self.assertEqual(self.codes(newer, owners=owners, owner="github:other")[0], ["owner"])
        self.assertEqual(self.codes(newer, owners={}, owner="github:someone")[0], ["no_owner"])

    def test_a_campaign_image_must_be_the_packages(self):
        files = {"mod.json": json.dumps(manifest()), "campaign/campaign.json": json.dumps({"schema": "srw64.campaign-image.v1", "id": "a.b", "stages": []})}
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], [])
        files["campaign/campaign.json"] = json.dumps({"schema": "srw64.campaign-image.v1", "id": "c.d", "stages": []})
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["campaign"])
        files["campaign/campaign.json"] = json.dumps({"schema": "srw64.campaign.v1", "id": "a.b"})
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["campaign"])
        # A campaign folder without its image is not a campaign (and the package is empty).
        files = {"mod.json": json.dumps(manifest()), "campaign/readme.txt": "x"}
        self.assertEqual(self.codes(self.zip("a.b-1.0.0.srw64mod", files))[0], ["empty"])

    def test_wording_uses_the_games_text(self):
        labels = json.loads((ROOT / "content/locales/zh-Hans.json").read_text(encoding="utf-8"))
        self.assertEqual(validate.wording(validate.Problem("field", "colour"), labels), "mod.json 有误（colour）")
        self.assertIn("mod.json", validate.wording(validate.Problem("no_manifest"), labels))
        self.assertIn("newer", validate.wording(validate.Problem("not_newer", "1 <= 1"), labels))
        self.assertIn("colour", validate.wording(validate.Problem("field", "colour"), None))

    def test_the_command(self):
        path = self.zip("a.b-1.0.0.srw64mod", self.good_files())
        self.assertEqual(validate.main([str(path), "--json"]), 0)
        self.assertEqual(validate.main([str(self.zip("a.b-1.0.srw64mod", self.good_files()))]), 1)


if __name__ == "__main__":
    unittest.main()
