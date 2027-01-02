"""web/src/lib/unit-package.ts, the unit MOD maker's package (docs/design/unit-mod-web-tool.md
W1), run under Node: what it writes passes tools/mods/validate.py, reads back the same, keeps
other makers' rows, and its own problem list catches what the validator would refuse."""
import base64
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE = ROOT / "web/src/lib/unit-package.ts"
NODE = shutil.which("node")

spec = importlib.util.spec_from_file_location("validate", ROOT / "tools/mods/validate.py")
validate = importlib.util.module_from_spec(spec)
sys.modules["validate"] = validate
spec.loader.exec_module(validate)

MODEL = {
    "pilots": [{"slug": "kai", "copy": 166, "voice": 166, "love": [{"with": 166, "mutual": True}], "combo_as": 166,
                "portrait": {"image": "art/kai.png", "hd": "art/kai-hd.png"},
                "names": {"ja": {"name": "カイ", "full": "カイ・テスト"}, "zh-Hans": {"name": "凯", "full": ""}, "en": {"name": "Kai"}},
                "data": {"melee": 200, "spirits": [["focus", 1], ["valor", 5]]}}],
    "units": [{"slug": "z", "copy": 48, "weapons": [193, 194, "@duo"], "forms": ["@wr"], "crew": [166], "inherits_from": 48, "work": 3,
               "names": {"ja": "Zテスト", "zh-Hans": "Z测试"}, "models": {"en": "MSZ-T"}, "data": {"hp": 6000, "terrain": {"space": "A"}}},
              {"slug": "wr", "copy": 49, "weapons": [199], "names": {"ja": "WRテスト"}, "models": {}, "data": {}}],
    "weapons": [{"slug": "duo", "copy": 196, "combination": {"units": ["@z", 228], "parts": [196, 899], "multiplier": 1.5},
                 "names": {"ja": "ダブル", "en": "Double"}, "data": {"en": 20, "ammo": -1}}],
}


def run(script: str):
    result = subprocess.run([NODE, "--input-type=module", "-e", script], capture_output=True, text=True, timeout=60)
    if result.returncode:
        raise AssertionError(result.stderr)
    return json.loads(result.stdout)


def call(function: str, *args):
    imports = f"import * as m from {json.dumps(MODULE.as_uri())};"
    return run(f"{imports} const args = {json.dumps(list(args))}; console.log(JSON.stringify(m.{function}(...args)));")


@unittest.skipUnless(NODE, "node is not installed")
class UnitMakerTests(unittest.TestCase):
    def six_files(self):
        folder = ROOT / "tests/mods/unit-maker-six-locales"
        return {str(p.relative_to(folder)): json.loads(p.read_text(encoding="utf-8"))
                for p in folder.rglob("*.json") if p.name != "mod.json"}

    def six_edit(self, edit=""):
        return run(f"import * as m from {json.dumps(MODULE.as_uri())};"
                   f"const f = {json.dumps(self.six_files())}; const r = m.fromFiles(f);"
                   f"{edit}; console.log(JSON.stringify(m.toFiles(r.model, r.kept)));")

    def test_six_locale_contract_matches_python(self):
        locales = run(f"import * as m from {json.dumps(MODULE.as_uri())}; console.log(JSON.stringify(m.LOCALES));")
        self.assertEqual(set(locales), set(validate.NAME_LOCALES))
        files = self.six_files()
        model = call("fromFiles", files)["model"]
        self.assertEqual(call("problems", model), [])
        self.assertEqual(validate.new_units_problem(files["data/new_units.json"]), "")
        self.assertEqual(validate.names_problem(files["dialogue/names.json"]), "")
        self.assertEqual(validate.battle_quotes_problem(files["dialogue/battle_quotes.json"]), ("", set()))

    def test_six_noop_and_unrelated_edit_preserve_all_translations(self):
        self.assertEqual(self.six_edit(), self.six_files())
        files = self.six_edit("r.model.units[0].data.hp = 6100; r.model.pilots[0].names.en.name = 'Edited'")
        expected = self.six_files()
        expected["dialogue/names.json"]["pilots"]["@six-pilot"]["en"]["name"] = "Edited"
        expected["data/units.json"] = {"@six-unit": {"hp": 6100}}
        self.assertEqual(files, expected)

    def test_six_regional_edits_are_independent(self):
        for loc, other in [("zh-Hant", "zh-Hant-HK"), ("zh-Hant-HK", "zh-Hant")]:
            files = self.six_edit(f"""
                const loc = {json.dumps(loc)};
                r.model.pilots[0].names[loc] = {{name:'New-P',full:'New-F'}};
                r.model.units[0].names[loc] = 'New-U'; r.model.units[0].models[loc] = 'New-M';
                r.model.weapons[0].names[loc] = 'New-W';
                const q = r.model.pilots[0].quotes;
                for (const line of [q.attack[0], ...q.special.flatMap(c => c.lines)]) line[loc] = 'New-Q';
            """)
            original = self.six_files()
            for kind in ["pilots", "units", "models", "weapons"]:
                row = next(iter(files["dialogue/names.json"][kind].values()))
                old = next(iter(original["dialogue/names.json"][kind].values()))
                self.assertEqual(row[other], old[other])
                self.assertNotEqual(row[loc], old[loc])
                self.assertEqual({k: v for k, v in row.items() if k != loc}, {k: v for k, v in old.items() if k != loc})
            q = files["dialogue/battle_quotes.json"]["pilots"]["@six-pilot"]
            old_q = original["dialogue/battle_quotes.json"]["pilots"]["@six-pilot"]
            old_lines = [old_q["attack"][0]] + [c["lines"][0] for c in old_q["special"]]
            for line, old_line in zip([q["attack"][0]] + [c["lines"][0] for c in q["special"]], old_lines):
                self.assertEqual(line[loc], "New-Q")
                self.assertEqual({k: v for k, v in line.items() if k != loc}, {k: v for k, v in old_line.items() if k != loc})
            self.assertEqual(validate.names_problem(files["dialogue/names.json"]), "")
            self.assertEqual(validate.battle_quotes_problem(files["dialogue/battle_quotes.json"]), ("", set()))

    def test_six_blank_overrides_stay_absent(self):
        files = self.six_edit("""
            for (const loc of ['zh-Hant', 'zh-Hant-HK']) {
                r.model.pilots[0].names[loc] = {name:''};
                r.model.units[0].names[loc] = ''; r.model.units[0].models[loc] = '';
                r.model.weapons[0].names[loc] = '';
                const q = r.model.pilots[0].quotes;
                for (const l of [q.attack[0], ...q.special.flatMap(c => c.lines)]) delete l[loc];
            }
        """)
        for part in files["dialogue/names.json"].values():
            if isinstance(part, dict):
                for row in part.values():
                    self.assertNotIn("zh-Hant", row)
                    self.assertNotIn("zh-Hant-HK", row)
        self.assertEqual(validate.names_problem(files["dialogue/names.json"]), "")
        self.assertEqual(self.six_roundtrip(files), files)

    def six_roundtrip(self, files):
        return run(f"import * as m from {json.dumps(MODULE.as_uri())}; const r = m.fromFiles({json.dumps(files)});"
                   "console.log(JSON.stringify(m.toFiles(r.model, r.kept)));")

    def test_regional_only_names_are_valid_optional_overrides(self):
        for loc in ["zh-Hant", "zh-Hant-HK"]:
            model = call("fromFiles", self.six_files())["model"]
            for kind in ["pilots", "units", "weapons"]:
                for entry in model[kind]:
                    entry["names"] = {loc: entry["names"][loc]}
            self.assertEqual(call("problems", model), [])
            self.assertEqual(validate.names_problem(call("toFiles", model)["dialogue/names.json"]), "")

    def test_regional_limits_are_checked(self):
        for loc in ["zh-Hant", "zh-Hant-HK"]:
            model = call("fromFiles", self.six_files())["model"]
            model["pilots"][0]["names"][loc]["name"] = "字" * 25
            model["units"][0]["models"][loc] = "型" * 49
            model["weapons"][0]["names"][loc] = "<bad>"
            model["pilots"][0]["quotes"]["special"][0]["lines"][0][loc] = "字" * 201
            codes = {p["code"] for p in call("problems", model)}
            self.assertTrue({"name_long", "name_chars", "quote_long"} <= codes)
            files = call("toFiles", model)
            self.assertTrue(validate.names_problem(files["dialogue/names.json"]))
            self.assertTrue(validate.battle_quotes_problem(files["dialogue/battle_quotes.json"])[0])

    def test_name_locale_validation_and_custom_quotes(self):
        model = call("fromFiles", self.six_files())["model"]
        model["units"][0]["names"]["zh-Hant-TW"] = "Typo"
        self.assertIn("name_locale", {p["code"] for p in call("problems", model)})
        self.assertTrue(validate.names_problem(call("toFiles", model)["dialogue/names.json"]))
        result = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const model = {json.dumps(model)};"
                     "console.log(JSON.stringify(m.problems(model, new Set(), ['zh-Hant-TW'])));")
        self.assertEqual(result, [])  # an explicitly supplied package language remains valid
        model["units"][0]["names"].pop("zh-Hant-TW")
        model["pilots"][0]["quotes"]["attack"][0]["custom-locale"] = "Custom"
        self.assertEqual(call("problems", model), [])
        self.assertEqual(validate.battle_quotes_problem(call("toFiles", model)["dialogue/battle_quotes.json"]), ("", set()))
        self.assertEqual(call("packageLocales", ["dialogue/custom-locale/language.json", "dialogue/names.json"]), ["custom-locale"])

    def test_name_maker_preserves_uneditable_new_entries(self):
        doc = self.six_files()["dialogue/names.json"]
        doc["pilots"]["166"] = {"zh-Hant-HK": {"name": "Original"}}
        doc["unit"] = {"zh-Hant-HK": "Team"}
        result = call("otherNameRows", doc, [], {"pilots": [166], "units": [48], "weapons": [196]})
        self.assertNotIn("166", result["pilots"])
        self.assertNotIn("unit", result)
        for kind in ["pilots", "units", "models", "weapons"]:
            key = next(k for k in doc[kind] if k.startswith("@"))
            self.assertEqual(result[kind][key], doc[kind][key])

    def test_preview_labels_follow_regional_fallback_without_filling_fields(self):
        names = {"ja": "JA", "zh-Hans": "CN", "zh-Hant": "TW", "zh-Hant-HK": "HK"}
        for loc in ["zh-Hant-HK", "zh-Hant", "zh-Hans", "ja"]:
            self.assertEqual(call("displayName", names, "zh-Hant-HK"), names.pop(loc))
        self.assertEqual(call("displayName", {"en": "EN", "ja": "JA"}, "ko"), "EN")

    def test_files_pass_the_validator(self):
        files = call("toFiles", MODEL)
        self.assertEqual(set(files), {"data/new_units.json", "data/pilots.json", "data/units.json", "data/weapons.json", "dialogue/names.json"})
        self.assertEqual(validate.new_units_problem(files["data/new_units.json"], {"art/kai.png", "art/kai-hd.png"}), "")
        for name in ("pilots.json", "units.json", "weapons.json"):
            self.assertEqual(validate.data_problem(name, files[f"data/{name}"]), "", name)
        self.assertEqual(validate.names_problem(files["dialogue/names.json"]), "")
        doc = files["data/new_units.json"]
        self.assertNotIn("voice", doc["pilots"]["kai"])        # the copy's voice is the default
        self.assertEqual(files["dialogue/names.json"]["pilots"]["@kai"]["zh-Hans"], {"name": "凯"})   # an empty full name is left out
        self.assertEqual(files["dialogue/names.json"]["models"], {"@z": {"en": "MSZ-T"}})
        self.assertNotIn("@wr", files["data/units.json"])        # nothing changed

    def test_weapon_slot_copy_and_round_trip(self):
        result = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const a={json.dumps(MODEL)};" + """
            const [u,v] = a.units;
            v.weapons.push(193);
            const edit = data => m.editWeaponSlot(a,u,0,data);
            edit({});
            const before = u.weapons[0];
            edit({power:3500});
            const first = u.weapons[0];
            edit({power:3500,post_move:true,terrain:{sea:'A'}});
            const files = structuredClone(m.toFiles(a)), errors = m.problems(a);
            const b = m.fromFiles(files);
            const again = m.toFiles(b.model,b.kept);
            edit({});
            console.log(JSON.stringify({before,first,files,errors,again,a}));
        """)
        self.assertEqual(result["before"], 193)
        self.assertEqual(result["errors"], [])
        files, key = result["files"], result["first"]
        self.assertEqual(files, result["again"])
        doc = files["data/new_units.json"]
        self.assertEqual(doc["weapons"][key[1:]], {"copy": 193, "inherits_from": 193})
        self.assertEqual(doc["units"]["z"]["weapons"], [key, 194, "@duo"])
        self.assertEqual(doc["units"]["wr"]["weapons"], [199, 193])
        rows = files["data/weapons.json"]
        self.assertEqual(set(rows), {"@duo", key})
        self.assertEqual(rows[key], {"power": 3500, "post_move": True, "terrain": {"sea": "A"}})
        self.assertEqual(validate.new_units_problem(doc, {"art/kai.png", "art/kai-hd.png"}), "")
        self.assertEqual(validate.data_problem("weapons.json", rows), "")
        self.assertEqual(result["a"]["weapons"], MODEL["weapons"])
        self.assertEqual(result["a"]["units"][0]["weapons"], MODEL["units"][0]["weapons"])

    def test_shared_weapon_slot_keeps_original_and_nested_data(self):
        a = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const a={json.dumps(MODEL)};" + """
            a.units[1].weapons.push('@duo');
            a.weapons[0].animation = {copy: 196};
            const data = {en:30,ammo:-1};
            m.editWeaponSlot(a,a.units[0],2,data);
            data.en = 40;
            a.weapons[1].names.en = 'Custom';
            a.weapons[1].animation.copy = 195;
            console.log(JSON.stringify(a));
        """)
        self.assertEqual(a["units"][1]["weapons"], [199, "@duo"])
        self.assertEqual(a["units"][0]["weapons"][2], "@" + a["weapons"][1]["slug"])
        self.assertEqual(a["weapons"][0], dict(MODEL["weapons"][0], animation={"copy": 196}))
        self.assertEqual(a["weapons"][1]["data"], {"en": 30, "ammo": -1})

    def test_read_back(self):
        files = call("toFiles", MODEL)
        again = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const f = {json.dumps(files)};"
                    "console.log(JSON.stringify(m.toFiles(m.fromFiles(f).model, m.fromFiles(f).kept)));")
        self.assertEqual(again, files)

    def test_other_rows_kept(self):
        kept = {"data/units.json": {"5": {"hp": 100}, "@gone": {"hp": 1}},
                "dialogue/names.json": {"schema": "srw64.mod-names.v1", "units": {"5": {"ja": "名前"}, "@gone": {"ja": "x"}}, "unit": {"ja": "部隊"}}}
        files = call("toFiles", MODEL, kept)
        self.assertEqual(files["data/units.json"], {"5": {"hp": 100}, "@z": {"hp": 6000, "terrain": {"space": "A"}}})
        self.assertEqual(files["dialogue/names.json"]["units"], {"5": {"ja": "名前"}, "@z": {"ja": "Zテスト", "zh-Hans": "Z测试"}, "@wr": {"ja": "WRテスト"}})
        self.assertEqual(files["dialogue/names.json"]["unit"], {"ja": "部隊"})

    @unittest.skipUnless((ROOT / "web/node_modules/fflate").is_dir(), "web/node_modules is not installed")
    def test_package_game_requirement(self):
        # The makers' "game" requirement: raised to what the changes need, never lowered from
        # a newer one the package had, four numbers included (0.5.4.1).
        module = (ROOT / "web/src/scripts/mod-package.ts").as_uri()
        got = run(f"const {{ packageForm }} = await import({json.dumps(module)});"
                  "const fields = {}; const root = { querySelector: (sel) => { const k = /data-f=\"([^\"]+)\"/.exec(sel)[1]; return fields[k] ??= { value: '' }; } };"
                  "const text = new Proxy({}, { get: (_, k) => String(k) });"
                  "const one = (kept, need) => { const f = packageForm(root, text, 'en', () => need);"
                  " f.fill({ id: 'a.b', version: '1.0.0', name: { en: 'x' }, license: 'CC0-1.0', ...(kept ? { game: kept } : {}) });"
                  " return f.manifest().manifest.game; };"
                  "console.log(JSON.stringify([one('>=0.5.4.1', '0.5.4'), one('>=0.5.4.1', '0.5.3'), one('>=0.5.2', '0.5.4'), one(null, '0.5.3'), one('>=0.5.5', '0.5.4')]));")
        self.assertEqual(got, [">=0.5.4.1", ">=0.5.4.1", ">=0.5.4", ">=0.5.3", ">=0.5.5"])

    def test_problems(self):
        self.assertEqual(call("problems", MODEL), [])
        bad = json.loads(json.dumps(MODEL))
        bad["units"][0]["forms"] = ["@nope"]
        bad["units"][1]["weapons"] = []
        bad["weapons"][0]["combination"]["parts"] = [196]
        bad["pilots"][0]["names"] = {"ja": {"name": "<カイ>"}}
        bad["units"].append({"slug": "Z", "copy": 1, "weapons": [1], "names": {"ja": "x"}, "models": {}, "data": {}})
        codes = {(p["where"], p["code"]) for p in call("problems", bad)}
        self.assertTrue({("units.z", "forms_bad"), ("units.wr", "weapons_count"), ("weapons.duo", "combination_parts"),
                         ("pilots.kai", "name_chars"), ("units.Z", "slug_bad")} <= codes, codes)
        # A borrowed flame: an original unit's, false for none, not one drawn from art of its own.
        for flame, ok in [(100, True), (False, True), (245, False), (354, False)]:
            one = json.loads(json.dumps(MODEL))
            one["units"][0]["flame"] = flame
            codes = {p["code"] for p in call("problems", one)}
            self.assertEqual("flame_bad" not in codes, ok, flame)
            doc = call("toFiles", one)["data/new_units.json"]
            self.assertEqual(doc["units"][one["units"][0]["slug"]]["flame"], flame)
            self.assertEqual(validate.new_units_problem(doc, {"art/kai.png", "art/kai-hd.png"}) == "", ok, flame)
        # The validator refuses the same things.
        files = call("toFiles", bad)
        self.assertNotEqual(validate.new_units_problem(files["data/new_units.json"]), "")
        self.assertNotEqual(validate.names_problem(files["dialogue/names.json"]), "")

    def test_final_dancouga_reads_back(self):
        # The sample package (sprites, scenes, an animation record, a combination, a crew):
        # read and written again, every file the maker owns comes out the same.
        folder = ROOT / "config/recomp/mods/final-dancouga"
        files = {path: json.loads((folder / path).read_text(encoding="utf-8"))
                 for path in ("data/new_units.json", "data/units.json", "data/weapons.json", "dialogue/names.json")}
        again = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const f = {json.dumps(files, ensure_ascii=False)};"
                    "const r = m.fromFiles(f); console.log(JSON.stringify(m.toFiles(r.model, r.kept)));")
        self.assertEqual(again, files)

    def test_rename(self):
        script = (f"import * as m from {json.dumps(MODULE.as_uri())}; const model = {json.dumps(MODEL)};"
                  "m.rename(model, 'weapons', 'duo', 'pair'); m.rename(model, 'units', 'z', 'zeta'); console.log(JSON.stringify(model));")
        model = run(script)
        self.assertEqual(model["units"][0]["weapons"][-1], "@pair")
        self.assertEqual(model["weapons"][0]["combination"]["units"][0], "@zeta")
        self.assertEqual(call("problems", model), [])

    def test_combine_icon_moves(self):
        # A combined unit without "over" leaves it out; an icon number out of range and an
        # original combined unit past 362 are problems the validator also refuses.
        model = {**MODEL, "units": [{**MODEL["units"][0], "forms": [], "combine": {"parts": ["@wr", 228], "over": []}, "icon": 978,
                                     "data": {"move_types": ["air", "space"], "funds": 3000, "exp": 120}}, MODEL["units"][1]]}
        files = call("toFiles", model)
        self.assertEqual(files["data/new_units.json"]["units"]["z"]["combine"], {"parts": ["@wr", 228]})
        self.assertEqual(validate.new_units_problem(files["data/new_units.json"]), "")
        self.assertEqual(validate.data_problem("units.json", files["data/units.json"]), "")
        self.assertEqual(call("problems", model), [])
        bad = {**model, "units": [{**model["units"][0], "icon": 2000, "combine": {"parts": ["@wr", 228], "over": [400]}}, MODEL["units"][1]]}
        self.assertEqual({p["code"] for p in call("problems", bad)}, {"icon_bad", "combine_over"})
        bad_files = call("toFiles", bad)
        self.assertNotEqual(validate.new_units_problem(bad_files["data/new_units.json"]), "")
        # Without "over", a part that combines in the original (219, Dancouga's eagle) is refused.
        taken = {**model, "units": [{**model["units"][0], "combine": {"parts": [219, 228], "over": []}}, MODEL["units"][1]]}
        self.assertEqual({p["code"] for p in call("problems", taken)}, {"combine_recipe_taken"})
        self.assertIn("219", validate.new_units_problem(call("toFiles", taken)["data/new_units.json"]))
        over = {**model, "units": [{**model["units"][0], "combine": {"parts": [219, 228], "over": [224]}}, MODEL["units"][1]]}
        self.assertEqual(call("problems", over), [])

    def test_quotes(self):
        # A character's own lines: empty ones left out, the file the validator takes, read back,
        # other characters' entries kept; the voices they name.
        quotes = {"attack": [{"ja": "行くぞ！", "zh-Hans": "上了！", "voice": "kai-1.ogg"}, {"ja": "", "en": ""}], "evade": [],
                  "special": [{"weapon": "@duo", "sometimes": True, "lines": [{"ja": "合わせろ！"}]},
                              {"opponent": 298, "situation": "evade", "lines": [{"ja": "遅い！"}]},
                              {"opponent": 298, "situation": "attack", "sometimes": True, "lines": [{"ja": "そこだ！"}]}]}
        model = {**MODEL, "pilots": [{**MODEL["pilots"][0], "quotes": quotes}]}
        kept = {"dialogue/battle_quotes.json": {"schema": "srw64.battle-quotes.v1", "pilots": {"other@x": {"attack": [{"ja": "あ"}]}, "@kai": {"light": [{"ja": "古い"}]}}}}
        files = call("toFiles", model, kept)
        doc = files["dialogue/battle_quotes.json"]
        why, voices = validate.battle_quotes_problem(doc)
        self.assertEqual((why, voices), ("", {"kai-1.ogg"}))
        self.assertEqual(doc["pilots"]["@kai"], {"attack": [{"ja": "行くぞ！", "zh-Hans": "上了！", "voice": "kai-1.ogg"}],
                                                  "special": [{"weapon": "@duo", "sometimes": True, "lines": [{"ja": "合わせろ！"}]},
                                                              {"opponent": 298, "situation": "evade", "lines": [{"ja": "遅い！"}]},
                                                              {"opponent": 298, "lines": [{"ja": "そこだ！"}]}]})
        self.assertIn("other@x", doc["pilots"])
        self.assertEqual(call("voicesOf", model), ["kai-1.ogg"])
        back = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const f = {json.dumps({**files, **{k: v for k, v in kept.items() if k not in files}}, ensure_ascii=False)};"
                   "const r = m.fromFiles(f); console.log(JSON.stringify(m.toFiles(r.model, r.kept)));")
        self.assertEqual(back["dialogue/battle_quotes.json"], doc)
        self.assertEqual(call("problems", model), [])
        long = {**MODEL, "pilots": [{**MODEL["pilots"][0], "quotes": {"attack": [{"zh-Hans": "没有日文"}, {"ja": "あ" * 43}],
                                                                           "special": [{"lines": [{"ja": "x"}]}, {"opponent": 400, "lines": [{"ja": "x"}]}]}}]}
        self.assertEqual({p["code"] for p in call("problems", long)}, {"quote_ja", "quote_long", "quote_special", "quote_opponent"})

    def test_sprites(self):
        # The maker's paths for the sample package's pictures are the ones it has, fields kept.
        doc = json.loads((ROOT / "config/recomp/mods/final-dancouga/data/new_units.json").read_text(encoding="utf-8"))
        for name, entry in doc["sprites"].items():
            self.assertEqual(call("placeSprite", entry, name, 1, True), entry, name)
        several = call("placeSprite", {"image": "", "origin": [10, 20], "mirror": False, "ticks": [3, 4], "loop": 1}, "beam", 2, True)
        self.assertEqual(several, {"frames": ["art/battle/beam-1.png", "art/battle/beam-2.png"], "origin": [10, 20], "mirror": False,
                                   "ticks": [3, 4], "loop": 1, "hd": ["art/battle/beam-1-hd.png", "art/battle/beam-2-hd.png"]})
        files = set(several["frames"]) | set(several["hd"])
        self.assertEqual(validate.sprites_problem({"beam": several}, files), "")
        # All ticks 1 is the default and goes; without HD there is none.
        self.assertEqual(call("placeSprite", {"image": "", "origin": [0, 0], "ticks": [1]}, "a", 1, False), {"image": "art/battle/a.png", "origin": [0, 0]})
        # "around" stays (a picture in a beam's place); none is the default.
        self.assertEqual(call("placeSprite", {"image": "", "origin": [0, 0], "around": [0, 2]}, "a", 1, False)["around"], [0, 2])
        self.assertNotIn("around", call("placeSprite", {"image": "", "origin": [0, 0], "around": [0, 0]}, "a", 1, False))

        model = {**MODEL, "units": [{**MODEL["units"][0], "pose": "@stand"}, MODEL["units"][1]],
                 "sprites": {"stand": {"image": "art/battle/stand.png", "origin": [59, 90]}}, "scenes": {"cut": "@stand", "old": [1, 2, 3]}}
        self.assertEqual(call("problems", model), [])
        renamed = run(f"import * as m from {json.dumps(MODULE.as_uri())}; const model = {json.dumps(model)};"
                      "m.renameSprite(model, 'stand', 'pose'); console.log(JSON.stringify(model));")
        self.assertEqual((renamed["units"][0]["pose"], renamed["scenes"], list(renamed["sprites"])), ("@pose", {"cut": "@pose", "old": [1, 2, 3]}, ["pose"]))
        broken = {**model, "sprites": {"stand": {"frames": ["a.png", "b.png"], "origin": [0, 0.5], "ticks": [1], "loop": 2, "hd": ["a-hd.png"]}},
                  "scenes": {"cut": "@gone"}, "units": [{**MODEL["units"][0], "pose": "@missing"}, MODEL["units"][1]]}
        codes = {p["code"] for p in call("problems", broken)}
        self.assertEqual(codes, {"sprite_hd", "sprite_origin", "sprite_ticks", "sprite_loop", "pose_missing", "scene_missing"})


@unittest.skipUnless(NODE, "node is not installed")
class ThunderstoreTests(unittest.TestCase):
    """web/src/lib/thunderstore.ts writes what tools/mods/thunderstore.py writes."""

    def test_same_as_the_script(self):
        spec = importlib.util.spec_from_file_location("thunderstore", ROOT / "tools/mods/thunderstore.py")
        script = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(script)
        module = (ROOT / "web/src/lib/thunderstore.ts").as_uri()
        long = "长" * 260
        for manifest in (
            {"schema": "srw64.mod.v1", "id": "test.webunits", "version": "1.2.0", "name": {"zh-Hans": "测试", "en": "Test"},
             "description": {"zh-Hans": "一台  新机体\n和人物", "en": "A new unit\tand a character"}, "license": "CC-BY-4.0",
             "authors": ["A", "B"], "game": ">=0.5.4", "requires": {"srw64.hd": ">=1.0.0"}},
            {"schema": "srw64.mod.v1", "id": "plain", "version": "0.1.0", "name": "Plain", "description": long, "license": "MIT", "game": ">=0.5.4"},
        ):
            file = f"{manifest['id']}-{manifest['version']}.srw64mod"
            parsed, problem = validate.parse_manifest(manifest)
            self.assertIsNone(problem)
            name = script.default_name(manifest["id"])
            got = run(f"import * as ts from {json.dumps(module)}; const m = {json.dumps(manifest, ensure_ascii=False)};"
                      f"console.log(JSON.stringify({{ name: ts.defaultName(m.id), readme: ts.readme(m, {json.dumps(file)}),"
                      f" manifest: ts.manifestFor(m, ts.defaultName(m.id)), zip: ts.zipName('Team', 'n', m.version) }}));")
            self.assertEqual(got["name"], name)
            self.assertEqual(got["readme"], script.readme(parsed, file))
            self.assertEqual(got["manifest"], script.thunderstore_manifest(parsed, name, "", {}))
            self.assertEqual(got["zip"], f"Team-n-{manifest['version']}.zip")


@unittest.skipUnless(NODE, "node is not installed")
class StoryTests(unittest.TestCase):
    """web/src/lib/story-image.ts compiles joins and reinforcements as tools/mods/story.py does."""

    def test_same_as_story_py(self):
        sys.path.insert(0, str(ROOT / "tools"))
        sys.path.insert(0, str(ROOT / "tools/mods"))
        import story
        module = (ROOT / "web/src/lib/story-image.ts").as_uri()
        joins = [{"id": "kai", "scene": 78, "at": "end", "pilot": "@kai", "unit": "@z", "level": -2,
                  "info": {"title": {"ja": "カイ", "zh-Hans": "凯"}, "text": {"ja": "クリアで加入"}, "inherit": True}},
                 {"id": "early", "scene": 12, "at": "opening", "pilot": 166, "unit": 228, "level": 3,
                  "info": {"title": {"ja": "早い"}, "text": {"ja": "開幕"}, "inherit": True}},
                 {"id": "plain", "scene": 5, "at": "end", "pilot": 18, "unit": "@z", "level": 0}]
        waves = [{"id": "rival", "scene": 78, "turn": 2, "phase": "player", "units": [
                     {"x": 10, "y": 9, "pilot": "@rival", "unit": "@rz", "side": "enemy", "level": 1, "upgrade": 0},
                     {"x": 12, "y": 10, "pilot": 289, "unit": 21, "side": "third_hostile", "level": 0, "upgrade": 3}]},
                 {"id": "late", "scene": 78, "turn": 5, "phase": "enemy", "units": [
                     {"x": 0, "y": 63, "pilot": 300, "unit": 100, "side": "player", "level": 20, "upgrade": 5}]}]
        got = run(f"import * as s from {json.dumps(module)}; const j = {json.dumps(joins, ensure_ascii=False)}, w = {json.dumps(waves)};"
                  "const image = s.compile(j, w); console.log(JSON.stringify({ image, source: s.source(j, w), back: s.read(image),"
                  " problems: s.storyProblems(j, w), empty: s.compile([], []) }));")
        self.assertEqual(got["image"], story.compile_story(got["source"]))
        self.assertEqual(got["back"], {"joins": joins, "waves": waves})
        self.assertEqual(got["problems"], [])
        self.assertIsNone(got["empty"])
        bad = run(f"import * as s from {json.dumps(module)};"
                  "console.log(JSON.stringify(s.storyProblems([{id: 'Bad', scene: 300, at: 'end', pilot: 999, unit: 'x', level: 200, info: {title: {}, text: {ja: 'a'}, inherit: false}}],"
                  " [{id: 'w', scene: 1, turn: 0, phase: 'player', units: [{x: 64, y: 0, pilot: 1, unit: 1, side: 'enemy', level: 0, upgrade: 0}]}])));")
        self.assertEqual({p["code"] for p in bad}, {"story_id", "story_scene", "join_pilot", "join_unit", "join_level", "info_ja", "wave_turn", "wave_unit"})


@unittest.skipUnless(NODE, "node is not installed")
class AnimationTests(unittest.TestCase):
    """web/src/lib/weapon-animation.ts and the exported records (web/src/data/weapon-animations.json)."""

    def test_records_and_cutins(self):
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        bank = ROOT / "web/src/data/weapon-animations.json"
        got = run(f"import * as a from {json.dumps(module)}; import fs from 'node:fs';"
                  f"const bank = JSON.parse(fs.readFileSync({json.dumps(str(bank))}, 'utf8'));"
                  "const beam = a.original(bank, 228), cannon = a.original(bank, 875);"
                  "cannon.actors.push(a.cutin('@cut', 'fire', false)); cannon.actors[0].x = 10; cannon.actors[0].y = 92; cannon.actors[0].h4 = 50;"
                  "const chained = a.cutin(1000, 'after', true), along = a.cutin(1001, 'with', false, 0x56);"
                  "console.log(JSON.stringify({ beam, cannon, counts: [bank.records.length, bank.weapons.length, bank.scenes.length, bank.poses.length],"
                  " h4: [chained.h4, along.h4, a.cutinTiming(0x4044), a.cutinTiming(0x8057)], box: a.actorBox(beam.actors[2], bank.scenes[56]), pose: bank.poses[55],"
                  " problems: [a.animationProblems(cannon, new Set(['cut'])), a.animationProblems(cannon, new Set()), a.animationProblems({ copy: 3 }, new Set())],"
                  " size: a.recordSize(cannon) }));")
        self.assertEqual(got["counts"], [1115, 1329, 1053, 365])
        # The original records as battle_graphics reads them (docs/data/battle-animation.md).
        self.assertEqual((got["beam"]["camera"], got["beam"]["hit"], got["beam"]["action"], got["beam"]["defender"], got["beam"]["sounds"]), (1, 6, 113, 125, [-2, 1, 5, 8]))
        self.assertEqual([x["behavior"] for x in got["beam"]["actors"]], [359, 124, 118])
        self.assertEqual(got["box"], {"x0": -321, "y0": -44, "x1": -65, "y1": -12})
        self.assertEqual(got["pose"][:4], [-49, -82, 47, 14])          # the HD pose 768 = 96 x 8
        self.assertEqual(got["h4"], [0x4056, 0x8056, {"timing": "fire", "phase": 0x44}, {"timing": "with", "phase": 0x57}])
        # The record written (终极断空我's 断空砲 the way the editor makes it) is one the validator takes.
        doc = {"schema": "srw64.new-units.v2", "scenes": {"cut": "@x"}, "sprites": {"x": {"image": "x.png", "origin": [64, 48], "mirror": False}},
               "weapons": {"w": {"copy": 875, "animation": got["cannon"]}}, "units": {"u": {"copy": 224, "weapons": ["@w"]}}}
        self.assertEqual(validate.new_units_problem(doc, {"x.png"}), "")
        self.assertEqual(got["problems"], [[], ["anim_scene"], []])
        self.assertEqual(got["size"], 8 + 2 * 4 + 2 + 16 * 3 + 2)
        bad = run(f"import * as a from {json.dumps(module)};"
                  "console.log(JSON.stringify(a.animationProblems({ camera: -1, hit: 0, action: 0, defender: 0, sounds: [1,2,3,4,5,6,7,8,9],"
                  " actors: [{ scene: 2000, x: 0, y: 0, z: 0, h4: 70000, h5: 0, h6: 0, behavior: 2 }] }, new Set())));")
        self.assertEqual(bad, ["anim_header", "anim_sounds", "anim_scene", "anim_numbers", "anim_behavior"])
        # Cut-ins go after the cut-ins at the head, before the effects; the package's own pictures
        # only on cut-ins for now.
        place = run(f"import * as a from {json.dumps(module)};"
                    "const c = a.cutin(1000, 'fire', false), e = { scene: 20, x: 0, y: 0, z: 0, h4: 0, h5: 190, h6: 0, behavior: 111 };"
                    "const own = { camera: 1, hit: 0, action: 83, defender: 125, sounds: [], actors: [{ ...e, scene: '@x' }] };"
                    "console.log(JSON.stringify([a.cutinPlace([]), a.cutinPlace([e]), a.cutinPlace([c, c, e]), a.animationProblems(own, new Set(['x']), true),"
                    " a.animationProblems({ ...own, actors: [a.cutin('@x', 'fire', false)] }, new Set(['x']), true), a.CUTIN_TICKS]));")
        self.assertEqual(place, [0, 0, 2, ["anim_own_effect"], [], 30])

    def test_generic_weapons(self):
        # The maker offers only these for now: each an original weapon whose animation has no
        # routine that computes with scene numbers or shows the lines after the speaker's.
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        generic = run(f"import * as a from {json.dumps(module)}; console.log(JSON.stringify(a.GENERIC_WEAPONS));")
        bank = json.loads((ROOT / "web/src/data/weapon-animations.json").read_text())
        self.assertEqual(sorted(map(int, bank["lines"])), [34, 139, 160, 194, 248, 303, 307, 323, 342, 343])
        risky = set(bank["complex"]) | set(map(int, bank["lines"]))
        self.assertGreaterEqual(len(generic), 10)
        for weapon in generic:
            behaviours = {actor[7] for actor in bank["records"][bank["weapons"][weapon]][5]}
            self.assertFalse(behaviours & risky, weapon)

    def test_scenes_around(self):
        # The beam (118) moves its actor to the scene resources +1 and +2: a package picture
        # there needs copies around it (the sprite's "around"), which the validator takes.
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        bank = ROOT / "web/src/data/weapon-animations.json"
        got = run(f"import * as a from {json.dumps(module)}; import fs from 'node:fs';"
                  f"const bank = JSON.parse(fs.readFileSync({json.dumps(str(bank))}, 'utf8'));"
                  "const beam = a.original(bank, 228); beam.actors[2].scene = '@b';"
                  "const has = (r) => () => r;"
                  "const fifty = a.original(bank, 57); fifty.actors[7].scene = '@b';"
                  "console.log(JSON.stringify([bank.steps['118'], bank.steps['125'] ?? null, bank.steps['351'], a.sceneSpan(bank.steps, 118), a.sceneSpan(bank.steps, 351),"
                  " a.animationProblems(beam, new Set(['b']), false, bank, has([0, 0])), a.animationProblems(beam, new Set(['b']), false, bank, has([0, 2])),"
                  " a.animationProblems(beam, new Set(['b']), false, bank, has(undefined)), bank.complex.includes(205), a.lockedPictures(a.original(bank, 228), bank.complex),"
                  " a.lockedPictures(fifty, bank.complex), a.animationProblems(fifty, new Set(['b']), false, bank, has([4, 9]))]));")
        self.assertEqual(got[:5], [[1, 2], None, [-1, 2, 4], {"low": 0, "high": 2}, {"low": -1, "high": 4}])
        self.assertEqual(got[5:8], [["anim_scene_set"], [], []])
        # Weapon 57's routines compute with scene numbers (205, 211): it keeps the original's pictures.
        self.assertEqual(got[8:], [True, False, True, ["anim_locked"]])
        doc = {"schema": "srw64.new-units.v2", "sprites": {"b": {"image": "b.png", "origin": [256, 16], "around": [0, 2]}}, "scenes": {"b": "@b"}}
        self.assertEqual(validate.new_units_problem(doc, {"b.png"}), "")
        doc["sprites"]["b"]["around"] = [0, 33]
        self.assertIn("around", validate.new_units_problem(doc, {"b.png"}))
        # The host's table is the exported one; an actor of the beam on the picture needs it.
        exported = json.loads(bank.read_text())
        self.assertEqual({str(b): list(r) for b, r in validate._STEPS.items()},
                         {k: [-min(0, *v), max(0, *v)] for k, v in exported["steps"].items()})
        self.assertEqual(sorted(validate._COMPLEX), exported["complex"])
        beam = json.loads(json.dumps(doc))
        beam["sprites"]["b"]["around"] = [0, 1]
        beam["weapons"] = {"w": {"copy": 228, "animation": {"camera": 1, "hit": 6, "action": 113, "defender": 125, "sounds": [],
                                                           "actors": [{"scene": "@b", "behavior": 118}]}}}
        self.assertIn("around\": [0, 2]", validate.new_units_problem(beam, {"b.png"}))
        beam["sprites"]["b"]["around"] = [0, 2]
        self.assertEqual(validate.new_units_problem(beam, {"b.png"}), "")
        # In 57's record (205 computes with scene numbers) a picture is refused, a cut-in's taken.
        beam["weapons"]["w"]["animation"]["actors"] = [{"scene": 479, "behavior": 205}, {"scene": "@b", "behavior": 125}]
        self.assertIn("原版的图", validate.new_units_problem(beam, {"b.png"}))
        beam["weapons"]["w"]["animation"]["actors"][1]["behavior"] = 240
        self.assertEqual(validate.new_units_problem(beam, {"b.png"}), "")

    def test_fire_point_and_recolour(self):
        # The fire point moves the effects placed somewhere (the beam), not the aiming pose or
        # the timer; melee with every effect at 0, 0 has none. A recoloured scene is one the
        # page, the validator and the host (tests/native_mod_data.cpp) all take.
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        bank = ROOT / "web/src/data/weapon-animations.json"
        got = run(f"import * as a from {json.dumps(module)}; import fs from 'node:fs';"
                  f"const bank = JSON.parse(fs.readFileSync({json.dumps(str(bank))}, 'utf8'));"
                  "const beam = a.original(bank, 228), missile = a.original(bank, 327), axe = a.original(bank, 391);"
                  "const before = a.firePoint(beam); const moved = a.moveFirePoint(beam, -47, 58);"
                  "const m0 = a.firePoint(missile); a.moveFirePoint(missile, m0.x - 10, m0.y + 5);"
                  "console.log(JSON.stringify({ before, moved, after: beam.actors.map((x) => [x.x, x.y]), missile: missile.actors.map((x) => [x.x, x.y]),"
                  " axe: [a.firePoint(axe), a.moveFirePoint(axe, 1, 1)],"
                  " ok: a.recolorProblem({ recolor: 56, colors: { '2': '#20e060' } }), empty: a.recolorProblem({ recolor: 56, colors: {} }),"
                  " bad: [a.recolorProblem({ recolor: 56, colors: { '2': 'green' } }), a.recolorProblem({ recolor: 9999, colors: { '2': '#000000' } }), a.recolorProblem({ recolor: 1, colors: { '2': '#000000' }, x: 1 })],"
                  " is: [a.isRecolor({ recolor: 56, colors: {} }), a.isRecolor('@x'), a.isRecolor([1, 2, 3])] }));")
        self.assertEqual(got["before"], {"x": -65, "y": 28})
        self.assertTrue(got["moved"])
        self.assertEqual(got["after"], [[0, 0], [0, 0], [-47, 58]])
        original = run(f"import * as a from {json.dumps(module)}; import fs from 'node:fs';"
                       f"const bank = JSON.parse(fs.readFileSync({json.dumps(str(bank))}, 'utf8'));"
                       "console.log(JSON.stringify(a.original(bank, 327).actors.map((x) => [x.x, x.y])));")
        self.assertEqual(got["missile"], [[x - 10, y + 5] for x, y in original])
        self.assertEqual(got["axe"], [None, False])
        self.assertEqual((got["ok"], got["empty"], got["bad"], got["is"]), (None, "recolor_empty", ["recolor_color", "recolor_scene", "recolor_field"], [True, False, False]))
        doc = {"schema": "srw64.new-units.v2", "scenes": {"green": {"recolor": 56, "colors": {"2": "#20e060", "11": "#02ff00"}}},
               "weapons": {"w": {"copy": 228, "animation": {"camera": 1, "hit": 6, "action": 113, "defender": 125, "sounds": [-2, 1, 5, 8],
                                                           "actors": [{"scene": "@green", "x": -47, "y": 58, "h5": 255, "behavior": 118}]}}},
               "units": {"u": {"copy": 55, "weapons": ["@w"]}}}
        self.assertEqual(validate.new_units_problem(doc), "")
        for bad in ({"recolor": 56, "colors": {}}, {"recolor": 56, "colors": {"2": "green"}}, {"recolor": 1053, "colors": {"2": "#000000"}},
                    {"recolor": 56, "colors": {"256": "#000000"}}, {"recolor": 56, "colors": {"2": "#000000"}, "tint": 1}):
            doc["scenes"]["green"] = bad
            self.assertNotEqual(validate.new_units_problem(doc), "", bad)
        # The page's own problem list (lib/unit-package.ts) agrees.
        model = {"pilots": [], "units": [], "weapons": [], "scenes": {"ok": {"recolor": 56, "colors": {"2": "#20e060"}}, "bad": {"recolor": 56, "colors": {}}}}
        codes = [p["code"] for p in call("problems", model)]
        self.assertEqual(codes.count("scene_recolor"), 1)

    def test_fire_point_edges(self):
        # The effects move as one: never apart where one would leave the record's range, never
        # onto 0, 0 (their routine would place them, and they would stop following), and an
        # unreadable point is no move.
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        bank = ROOT / "web/src/data/weapon-animations.json"
        got = run(f"import * as a from {json.dumps(module)}; import fs from 'node:fs';"
                  f"const bank = JSON.parse(fs.readFileSync({json.dumps(str(bank))}, 'utf8'));"
                  "const pos = (r) => r.actors.map((x) => [x.x, x.y]);"
                  "const missile = a.original(bank, 327), m0 = pos(missile);"
                  "const far = a.moveFirePoint(missile, 99999, -99999), m1 = pos(missile);"
                  "const back = a.moveFirePoint(missile, -99999, 99999), m2 = pos(missile);"
                  "const beam = a.original(bank, 228), b0 = pos(beam);"
                  "const origin = a.moveFirePoint(beam, 0, 0), b1 = pos(beam), fire = a.firePoint(beam);"
                  "const nan = [a.moveFirePoint(beam, NaN, 0), a.moveFirePoint(beam, 0, Infinity)], b2 = pos(beam);"
                  "const act = (x, y) => ({ scene: 56, x, y, z: 0, h4: 0, h5: 255, h6: 0, behavior: 118 });"
                  "const two = { camera: 1, hit: 6, action: 113, defender: 125, sounds: [], actors: [act(10, 0), act(20, 0)] };"
                  "const second = a.moveFirePoint(two, -20, 0), t1 = pos(two);"
                  "console.log(JSON.stringify({ m0, far, m1, back, m2, b0, origin, b1, fire, nan, b2, second, t1,"
                  " moving: [a.original(bank, 228).actors.filter(a.movesWithFirePoint).length, beam.actors.filter(a.movesWithFirePoint).length] }));")
        moving = [i for i, (x, y) in enumerate(got["m0"]) if (x, y) != (0, 0)]
        self.assertGreater(len(moving), 1)
        self.assertTrue(got["far"])
        offsets = lambda ps: [(ps[i][0] - ps[moving[0]][0], ps[i][1] - ps[moving[0]][1]) for i in moving]
        for ps in (got["m1"], got["m2"]):
            self.assertEqual(offsets(ps), offsets(got["m0"]))       # kept their places to each other
            self.assertTrue(all(-32768 <= v <= 32767 for i in moving for v in ps[i]))
        self.assertTrue(any(v in (-32768, 32767) for i in moving for v in got["m1"][i]))   # went as far as it could
        self.assertTrue(got["origin"])
        self.assertNotEqual(got["fire"], {"x": 0, "y": 0})
        self.assertEqual(abs(got["fire"]["x"]) + abs(got["fire"]["y"]), 1)   # one step past 0, 0
        self.assertEqual(got["moving"][0], got["moving"][1])                  # none dropped out
        self.assertEqual(got["nan"], [False, False])
        self.assertEqual(got["b2"], got["b1"])
        self.assertTrue(got["second"])
        self.assertNotIn([0, 0], got["t1"])
        self.assertEqual(got["t1"][1][0] - got["t1"][0][0], 10)

    def test_recolour_editing(self):
        # What the colour panel does (lib/weapon-animation.ts applyRecolor, pruneRecolors): a copy's
        # record recoloured keeps its scene once it is the weapon's own; actors recoloured apart
        # get scenes apart; a long slug still makes a name the game takes.
        module = (ROOT / "web/src/lib/weapon-animation.ts").as_uri()
        got = run(f"import * as a from {json.dumps(module)};"
                  "const act = (scene) => ({ scene, x: -40, y: 20, z: 0, h4: 0, h5: 255, h6: 0, behavior: 118 });"
                  "const rec = (...actors) => ({ camera: 1, hit: 6, action: 113, defender: 125, sounds: [-2, 1, 5, 8], actors });"
                  # A copy's record: recoloured, then made the weapon's own; the weapon still a copy when it is applied.
                  "const s1 = {}, preview = rec(act(56)), weapon = { animation: { copy: 228 } };"
                  "a.applyRecolor(s1, preview.actors, preview.actors, { '2': '#20e060' }, 'w');"
                  "weapon.animation = preview; a.pruneRecolors(s1, [weapon.animation]);"
                  "const copy = { scenes: s1, scene: preview.actors[0].scene };"
                  # Two actors of one row, recoloured one at a time, then one of a shared pair alone.
                  "const s2 = {}, r2 = rec(act(56), act(56));"
                  "a.applyRecolor(s2, r2.actors, [r2.actors[0]], { '2': '#ff0000' }, 'w');"
                  "a.applyRecolor(s2, r2.actors, [r2.actors[1]], { '2': '#0000ff' }, 'w');"
                  "const apart = { scenes: JSON.parse(JSON.stringify(s2)), names: r2.actors.map((x) => x.scene) };"
                  "const s3 = {}, r3 = rec(act(56), act(56));"
                  "a.applyRecolor(s3, r3.actors, r3.actors, { '2': '#ff0000' }, 'w');"
                  "const shared = r3.actors.map((x) => x.scene);"
                  "a.applyRecolor(s3, r3.actors, [r3.actors[0]], { '2': '#00ff00' }, 'w');"
                  "const split = { scenes: JSON.parse(JSON.stringify(s3)), names: r3.actors.map((x) => x.scene) };"
                  "a.applyRecolor(s3, r3.actors, [r3.actors[0]], {}, 'w'); a.pruneRecolors(s3, [r3]);"
                  "const reset = { scenes: s3, names: r3.actors.map((x) => x.scene) };"
                  # The longest slug, the last row, its name taken.
                  "const slug = 'a'.repeat(40), n1 = a.recolorName(slug, 1052, () => false), n2 = a.recolorName(slug, 1052, (n) => n === n1);"
                  "const same = [a.sameColor('#f8f8f8', '#ffffff'), a.sameColor('#000000', '#080000'), a.sameColor('#000000', 'black')];"
                  "console.log(JSON.stringify({ copy, apart, shared, split, reset, n1, n2, same }));")
        name = got["copy"]["scene"][1:]
        self.assertEqual(got["copy"]["scenes"], {name: {"recolor": 56, "colors": {"2": "#20e060"}}})
        doc = {"schema": "srw64.new-units.v2", "scenes": got["copy"]["scenes"],
               "weapons": {"w": {"copy": 228, "animation": {"camera": 1, "hit": 6, "action": 113, "defender": 125, "sounds": [-2, 1, 5, 8],
                                                           "actors": [{"scene": got["copy"]["scene"], "x": -40, "y": 20, "h5": 255, "behavior": 118}]}}},
               "units": {"u": {"copy": 55, "weapons": ["@w"]}}}
        self.assertEqual(validate.new_units_problem(doc), "")
        a0, a1 = got["apart"]["names"]
        self.assertNotEqual(a0, a1)
        self.assertEqual(got["apart"]["scenes"][a0[1:]]["colors"], {"2": "#ff0000"})
        self.assertEqual(got["apart"]["scenes"][a1[1:]]["colors"], {"2": "#0000ff"})
        self.assertEqual(got["shared"][0], got["shared"][1])
        s0, s1 = got["split"]["names"]
        self.assertNotEqual(s0, s1)
        self.assertEqual(got["split"]["scenes"][s0[1:]]["colors"], {"2": "#00ff00"})
        self.assertEqual(got["split"]["scenes"][s1[1:]]["colors"], {"2": "#ff0000"})   # the one left out kept its colours
        self.assertEqual(got["reset"]["names"][0], 56)
        self.assertEqual(list(got["reset"]["scenes"]), [s1[1:]])                     # the unnamed scene went
        for n in (got["n1"], got["n2"]):
            self.assertLessEqual(len(n), 40)
            self.assertTrue(validate.NAME.fullmatch(n), n)
        self.assertNotEqual(got["n1"], got["n2"])
        self.assertEqual(got["same"], [True, False, False])


@unittest.skipUnless(NODE, "node is not installed")
class PixelsTests(unittest.TestCase):
    def test_foot(self):
        # The default origin of the sample's stand (59, 90 by hand) comes out within a few pixels.
        from PIL import Image
        image = Image.open(ROOT / "config/recomp/mods/final-dancouga/art/battle/stand.png").convert("RGBA")
        pixels = (ROOT / "web/src/lib/pixels.ts").as_uri()
        data = base64.b64encode(image.tobytes()).decode()
        x, y = run(f"import {{ foot }} from {json.dumps(pixels)}; const a = new Uint8Array(Buffer.from({json.dumps(data)}, 'base64'));"
                   f"console.log(JSON.stringify(foot(a, {image.width}, {image.height})));")
        self.assertLessEqual(abs(x - 59), 4)
        self.assertLessEqual(abs(y - 90), 1)
        self.assertEqual(run(f"import {{ foot }} from {json.dumps(pixels)}; console.log(JSON.stringify(foot(new Uint8Array(16), 2, 2)));"), [1, 1])

    def test_reduce(self):
        # A 96×96 gradient with a transparent band: at most 63 colours, RGBA5551 channels, alpha cut at half.
        pixels = (ROOT / "web/src/lib/pixels.ts").as_uri()
        script = (f"import {{ reduce, five }} from {json.dumps(pixels)};"
                  "const w = 96, a = new Uint8ClampedArray(w * w * 4);"
                  "for (let y = 0; y < w; y++) for (let x = 0; x < w; x++) { const i = (y * w + x) * 4;"
                  "  a[i] = x * 2.6; a[i + 1] = y * 2.6; a[i + 2] = (x + y) * 1.3; a[i + 3] = y < 10 ? 100 : 255; }"
                  "const n = reduce(a, 63); const colours = new Set(); let bad = 0, clear = 0;"
                  "for (let i = 0; i < a.length; i += 4) { if (!a[i + 3]) { clear += a[i] + a[i + 1] + a[i + 2] === 0 ? 1 : 0; continue; }"
                  "  colours.add(a[i] * 65536 + a[i + 1] * 256 + a[i + 2]); for (const c of [a[i], a[i + 1], a[i + 2]]) if (five(c) !== c) bad++; }"
                  "console.log(JSON.stringify({ n, colours: colours.size, bad, clear }));")
        result = run(script)
        self.assertLessEqual(result["colours"], 63)
        self.assertEqual(result["n"], result["colours"])
        self.assertGreater(result["colours"], 30)
        self.assertEqual(result["bad"], 0)
        self.assertEqual(result["clear"], 96 * 10)


if __name__ == "__main__":
    unittest.main()
