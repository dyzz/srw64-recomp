"""tools/mods/story.py: a story MOD source becomes the image the host loads
(src/host/story_mod.hpp, docs/design/mod-packages.md §7), and pack.py compiles it into
the package."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
EXAMPLE = ROOT / "config/recomp/mods/master-asia"


def load(name: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / f"tools/mods/{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


story = load("story")
pack = load("pack")


def source(*events):
    return {"schema": story.SCHEMA, "events": list(events)}


def event(**fields):
    row = {"id": "e", "scene": 129, "when": {"defeated": 18}, "do": [{"set": {"131": 3}}]}
    row.update(fields)
    return row


class StoryTests(unittest.TestCase):
    def test_example(self):
        image = story.compile_story(json.loads((EXAMPLE / "story/master.json").read_text(encoding="utf-8")))
        self.assertEqual(image["schema"], story.IMAGE_SCHEMA)
        persuade, refused, joins, persuade_oz, refused_oz, joins_oz, comes, comes_oz = image["events"]
        # Across stages: the persuasions set a long-term flag the next stages read with the roster.
        self.assertEqual((persuade["set_flags"], persuade_oz["set_flags"]), (["persuaded"], ["persuaded"]))
        self.assertEqual((comes["scene"], comes["trigger"], comes["roster"], comes["flags"]),
                         (81, "after_opening", {"pilots": [18]}, ["persuaded"]))
        self.assertEqual(comes_oz["scene"], 96)
        # The OZ route's scene 137: its talk variable is 133, and the refusal stops once persuaded.
        self.assertEqual([e["scene"] for e in (persuade_oz, refused_oz, joins_oz)], [137] * 3)
        self.assertEqual((persuade_oz["vars"], refused_oz["not_fired"], joins_oz["fired"]),
                         ({"133": 0}, ["persuade-oz"], ["persuade-oz"]))
        self.assertIn("3D52 2,0,4", persuade_oz["listing"])
        self.assertEqual((refused["trigger"], refused["kills_below"], refused["repeat"]), ("persuade", {"4": 50}, False))
        self.assertEqual((persuade["trigger"], persuade["params"], persuade["vars"], persuade["kills"]),
                         ("persuade", [4, 18], {"131": 0}, {"4": 50}))
        self.assertEqual((joins["trigger"], joins["fired"]), ("after_end", ["persuade"]))
        self.assertEqual(joins["words"][-6:], [0x3D5A, 18, 0, 27, 500, 0xFFFF])
        self.assertEqual(joins["levels"], [[len(joins["words"]) - 4, 4]])   # its level operand, as Domon's
        offset = story.compile_story(source(event(do=[{"join": {"pilot": 18, "unit": 27, "level": {"offset": -2}}}])))["events"][0]
        self.assertEqual((offset["words"][:5], offset["levels"]), ([0x3D5A, 18, 0xFFFE, 27, 500], []))
        self.assertEqual(len(image["texts"]), 36)
        # Each line's place holds the placeholder; its index is in "texts".
        for at, index in persuade["texts"] + refused["texts"] + joins["texts"]:
            self.assertLess(index, 36)
        self.assertEqual([persuade["words"][at] for at, _ in persuade["texts"]], [story.TEXT] * 7)
        self.assertEqual(image["texts"][1]["speaker"], 18)

    def test_machine_change_and_crew(self):
        # The Final Dancouga package (config/recomp/mods/final-dancouga): 3D5A as the original's
        # 224-for-223 change, a unit-only removal, an unlock; the crew is the host's.
        got = story.compile_story(source(event(do=[{"replace": {"pilot": 171, "unit": 224, "with": 314}},
                                                   {"remove_unit": {"pilot": 166, "unit": 228}},
                                                   {"crew": {"unit": 314, "pilots": [171, 168, 170, 169, 166]}},
                                                   {"unlock": 881}])))["events"][0]
        self.assertEqual(got["listing"][:3], ["3D5A 171,0,314,224", "3D5A 166,0,228,3000", "3D6F 881"])
        self.assertEqual(got["crew"], [{"unit": 314, "pilots": [171, 168, 170, 169, 166]}])
        # New characters by name (#37): one put on the roster without a unit, then crew of a new unit.
        named = story.compile_story(source(event(do=[{"join": {"pilot": "@miku", "unit": 228}},
                                                     {"remove_unit": {"pilot": "@miku", "unit": 228}},
                                                     {"join": {"pilot": "@masato", "unit": "@zeorymer"}},
                                                     {"crew": {"unit": "@zeorymer", "pilots": ["@masato", "@miku", 166]}}])))["events"][0]
        self.assertEqual(named["crew"], [{"unit": "@zeorymer", "pilots": ["@masato", "@miku", 166]}])
        self.assertIn([6, "@miku", "pilot"], named["numbers"])   # remove_unit's pilot, numbered by the host
        for bad in ({"crew": {"unit": 314, "pilots": []}}, {"replace": {"pilot": 171, "unit": 224}}, {"remove_unit": {"pilot": 999, "unit": 228}},
                    {"crew": {"unit": 314, "pilots": ["miku"]}}):
            with self.assertRaises(story.StoryError):
                story.compile_story(source(event(do=[bad])))

    def test_super_earthgain_package(self):
        document = json.loads((ROOT / "config/recomp/mods/super-earthgain/story/kurtz.json").read_text(encoding="utf-8"))
        image = story.compile_story(document)
        recruit, build = image["events"]
        for event in (recruit, build):
            self.assertEqual((event["scene"], event["trigger"]), (124, "after_end"))
            self.assertFalse(event.get("vars"))
            self.assertFalse(event.get("kills"))
        self.assertEqual(recruit["roster"], {"pilots": [27], "units": [34]})
        self.assertEqual(recruit["not_roster"], {"pilots": [31]})
        self.assertEqual(recruit["listing"], ["3D5A 31,0,35,500", "3D6C 35,3", "FFFF"])
        self.assertEqual(build["builds"], ["@super"])
        self.assertEqual(build["listing"], ["3E13 21,2", "FFFF"])
        self.assertEqual(build["roster"], {"pilots": [27, 31], "units": [34, 35]})
        self.assertEqual(build["not_roster"], {"units": ["@super"]})
        self.assertEqual(image["stage_info"][0]["done"], {"units": ["@super"]})

    def test_stage_info(self):
        # Hidden elements a package adds to a scene's stage information page (stage_info.cpp).
        info = {"scene": 78, "title": {"ja": "ファイナルダンクーガ", "en": "Final Dancouga"}, "text": {"ja": "入手"},
                "done": {"units": ["@final"], "pilots": [166]}}
        image = story.compile_story({**source(event()), "stage_info": [info]})
        self.assertEqual(image["stage_info"], [info])
        self.assertNotIn("stage_info", story.compile_story(source(event())))
        for bad in ({**info, "scene": 256}, {**info, "title": {"en": "X"}}, {**info, "text": {"ja": "", "en": "X"}},
                    {**info, "done": {"units": [999]}}, {**info, "extra": 1}):
            with self.assertRaises(story.StoryError):
                story.compile_story({**source(event()), "stage_info": [bad]})

    def test_inherit(self):
        # Granted again in a later playthrough (legacy.cpp): joins and machines, in the grants' form.
        info = {"id": "final", "scene": 78, "title": {"ja": "ファイナルダンクーガ"}, "text": {"ja": "入手"},
                "done": {"units": ["@final"]},
                "inherit": {"after": [78], "do": [{"join": {"pilot": 166, "unit": 102, "level": {"like": 166}}},
                                                  {"build": "@final"}, {"unlock": "@cannon"},
                                                  {"replace": {"pilot": 166, "unit": 102, "with": "@final"}},
                                                  {"join": {"pilot": "@kai", "unit": 5, "level": {"offset": -3}}},
                                                  {"crew": {"unit": "@final", "pilots": [166, 167]}}]}}
        grant = story.compile_story({**source(event()), "stage_info": [info]})["stage_info"][0]["inherit"]
        self.assertEqual(grant, {"after": [78], "commands": [["3D5A", 166, {"like": 166}, 102, 500], ["3D6F", "@cannon"],
                                                             ["3D5A", 166, 0, "@final", 102], ["3D5A", "@kai", -3, 5, 500]],
                                 "crew": [{"unit": "@final", "pilots": [166, 167]}], "builds": ["@final"]})
        for bad in ({k: v for k, v in info.items() if k != "id"}, {k: v for k, v in info.items() if k != "done"},
                    {**info, "inherit": {"do": [{"build": "@final"}]}},
                    {**info, "inherit": {"after": [78], "do": [{"set": {"5": 0}}]}},
                    {**info, "inherit": {"after": [78], "do": [{"say": 4, "text": {"ja": "x"}}]}},
                    {**info, "inherit": {"after": [78], "do": []}}, {**info, "id": "Final"}):
            with self.assertRaises(story.StoryError):
                story.compile_story({**source(event()), "stage_info": [bad]})
        with self.assertRaises(story.StoryError):
            story.compile_story({**source(event()), "stage_info": [info, info]})

    def test_deployments(self):
        # The package's own groups (story_mod.hpp assign_groups): numbered by the host per scene.
        wave = {"id": "wave", "scene": 129, "units": [{"x": 10, "y": 5, "pilot": "@rival", "unit": "@zaku", "level": 2},
                                                      {"x": 11, "y": 5, "pilot": 289, "unit": 21, "side": "third_hostile"}]}
        row = event(do=[{"deploy": "wave"}, {"leave_group": "wave"}, {"deploy": 3}])
        image = story.compile_story({**source(row), "deployments": [wave]})
        self.assertEqual(image["deployments"], [{"id": "wave", "scene": 129, "records": [
            {"x": 10, "y": 5, "pilot": "@rival", "unit": "@zaku", "side": 1, "level": 2, "upgrade": 0},
            {"x": 11, "y": 5, "pilot": 289, "unit": 21, "side": 4, "level": 0, "upgrade": 0}]}])
        e = image["events"][0]
        self.assertEqual(e["listing"][:3], ["3D45 65533", "3D46 65533,1", "3D45 3"])
        self.assertEqual(e["groups"], [[1, "wave", False], [3, "wave", True]])
        for bad in ({**wave, "scene": 130}, {**wave, "units": []}, {**wave, "units": [{**wave["units"][0], "side": "ally"}]},
                    {**wave, "units": [{**wave["units"][0], "x": 64}]}, {**wave, "id": "Wave"}):
            with self.assertRaises(story.StoryError):
                story.compile_story({**source(row), "deployments": [bad]})
        with self.assertRaises(story.StoryError):
            story.compile_story(source(event(do=[{"deploy": "nope"}])))

    def test_new_speaker(self):
        # A package's new character speaks by name; the host numbers it (story_mod.hpp add_image).
        image = story.compile_story(source(event(do=[{"say": "@kai", "text": {"ja": "よろしく"}}])))
        self.assertEqual(image["texts"][0]["speaker"], "@kai")
        with self.assertRaises(story.StoryError):
            story.compile_story(source(event(do=[{"say": 361, "text": {"ja": "x"}}])))

    def test_hong_kong_lines(self):
        # Every built-in language, Hong Kong's included, through the web compiler (2026-11-29 review).
        quote = {"id": "probe", "scene": 129, "who": 4, "when": "attack",
                 "text": {"ja": "いくぞ！", "zh-Hant": "上吧！", "zh-Hant-HK": "衝呀！"}}
        image = story.compile_story({**source(event(do=[{"say": 4, "text": {"ja": "よし", "zh-Hant-HK": "好"}}])), "battle_lines": [quote]})
        self.assertEqual(image["texts"][0]["lines"], {"ja": "よし", "zh-Hant-HK": "好"})
        self.assertEqual(image["texts"][image["quotes"][0]["text"]]["lines"]["zh-Hant-HK"], "衝呀！")
        self.assertEqual(set(story.LOCALES) - {"zh-Hans", "en", "ko"}, {"ja", "zh-Hant", "zh-Hant-HK"})

    def test_if_else_as_the_original(self):
        image = story.compile_story(source(event(do=[{"if": {"var": 128, "is": 2}, "then": [{"deploy": 12}], "else": [{"deploy": 11}]}])))
        self.assertEqual(image["events"][0]["words"],
                         [0x3E14, 0, 0x3E03, 128, 2, 1, 0x3D45, 12, 0x3E14, 1, 0x3E1D, 0x3E08, 0, 0x3D45, 11, 0x3E1D, 0xFFFF])
        image = story.compile_story(source(event(do=[{"if": {"var": 131, "is": 1}, "then": [{"bgm": 11}]}])))
        self.assertEqual(image["events"][0]["words"], [0x3E14, 0, 0x3E03, 131, 1, 0, 0x3D3A, 11, 0x3E1D, 0xFFFF])

    def test_triggers(self):
        cases = [({"turn": {"turn": 3, "side": "enemy"}}, "turn", [2, 2]),
                 ({"battle": {"between": [4, 0], "moment": "before"}}, "battle_before", [4, 0]),
                 ({"enemies_gone": True}, "enemies_gone", [4, 254]),
                 ({"remaining": {"side": "third", "at_most": 2}}, "remaining", [1, 2, 4]),
                 ({"hp_below": {"who": 18, "percent": 30}}, "hp_below", [18, 30]),
                 ({"after": "opening"}, "after_opening", [])]
        for when, name, params in cases:
            got = story.compile_story(source(event(when=when)))["events"][0]
            self.assertEqual((got["trigger"], got["params"]), (name, params), when)

    def test_mistakes(self):
        bad = [
            source(event(when={"turn": {"turn": 0}})),
            source(event(when={"after": "middle"})),
            source(event(do=[{"say": 4, "text": {"zh-Hans": "无日文"}}])),
            source(event(do=[{"say": 4, "text": {"ja": "あ<STOP>い"}}])),
            source(event(do=[{"say": 4, "text": {"ja": "あ" * 201}}])),
            source(event(do=[{"jump": 3}])),
            source(event(do=[{"set": {"131": 4}}])),
            source(event(**{"if": {"kills": {"4": 0}}})),
            source(event(**{"if": {"roster": {"pilots": [400]}}})),
            source(event(**{"if": {"roster": {"people": [4]}}})),
            source(event(**{"if": {"flags": ["Bad Flag"]}})),
            source(event(set_flags=["ok", "x" * 33])),
            source(event(do=[{"join": {"pilot": 18, "unit": 27, "level": {"like": 4, "offset": 1}}}])),
            source(event(do=[{"join": {"pilot": 18, "unit": 27, "level": {"offset": 99}}}])),
            source(event(**{"if": {"kills": {"361": 5}}})),
            source(event(do=[{"op": "3D45", "args": [1, 2]}])),
            source(event(), event()),
            source(event(**{"if": {"fired": ["nope"]}})),
            source(event(when={"after": "end"}, repeat=True)),
            {"schema": story.SCHEMA, "events": [], "extra": 1},
        ]
        for document in bad:
            with self.assertRaises(story.StoryError, msg=json.dumps(document, ensure_ascii=False)[:120]):
                story.compile_story(document)

    def test_lines_files(self):
        # Lines named "@key" come from story/<locale>/*.txt (docs/guide/story-mods/README.md);
        # the package keeps only the compiled story.
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "src"
            (src / "story/ja").mkdir(parents=True)
            (src / "story/zh-Hans").mkdir(parents=True)
            (src / "story/zh-Hant-HK").mkdir(parents=True)
            (src / "mod.json").write_text(json.dumps({"schema": "srw64.mod.v1", "id": "test.lines", "version": "1.0.0", "game": "*",
                                                      "authors": ["test"], "license": "CC0-1.0", "name": {"en": "Lines"}}), encoding="utf-8")
            (src / "story/s.json").write_text(json.dumps(source(event(do=[{"say": 4, "text": "@shout"}]))
                                              | {"stage_info": [{"scene": 129, "title": "@info", "text": {"ja": "本文"}}]}), encoding="utf-8")
            (src / "story/ja/lines.txt").write_text("# 第129話\n@shout ドモン\n「師匠！」\n\n@info\n隠し要素\n", encoding="utf-8")
            (src / "story/zh-Hans/lines.txt").write_text("@shout 多蒙\n\\# “师父！”\n", encoding="utf-8")
            # Hong Kong's own lines, which the web compiler once refused (2026-11-29 review).
            (src / "story/zh-Hant-HK/lines.txt").write_text("@shout 杜文\n「師父！」\n", encoding="utf-8")
            folder, _, _ = pack.build_package(src, Path(tmp) / "out", archive=False)
            image = json.loads((folder / "story/s.json").read_text(encoding="utf-8"))
            self.assertEqual(image["texts"][0]["lines"], {"ja": "「師匠！」", "zh-Hans": "# “师父！”", "zh-Hant-HK": "「師父！」"})
            self.assertEqual(image["stage_info"][0]["title"], {"ja": "隠し要素"})
            self.assertFalse((folder / "story/ja").exists())
            for text, why in [("@shout\n一\n二\n", "一行"), ("「師匠！」\n", "@名字"), ("@shout\n一\n@shout\n二\n", "两次"),
                              ("@Shout\n一\n", "名字")]:
                (src / "story/ja/lines.txt").write_text(text, encoding="utf-8")
                with self.assertRaises(story.StoryError) as caught:
                    story.load_lines(src / "story")
                self.assertIn(why, str(caught.exception))
            with self.assertRaises(story.StoryError) as caught:
                story.compile_story(source(event(do=[{"say": 4, "text": "@missing"}])), lines={})
            self.assertIn("@missing", str(caught.exception))

    def test_pack_compiles_the_story(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder, _, manifest = pack.build_package(EXAMPLE, Path(tmp), archive=False)
            self.assertEqual(manifest["id"], "srw64.master-asia")
            image = json.loads((folder / "story/master.json").read_text(encoding="utf-8"))
            self.assertEqual(image["schema"], story.IMAGE_SCHEMA)
            self.assertTrue((folder / "data/pilots.json").is_file())


if __name__ == "__main__":
    unittest.main()
