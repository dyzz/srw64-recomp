import copy
import json
from pathlib import Path
import tempfile
import unittest

from srw64_native.assets import compile_art, portrait_lookup
from srw64_native.catalog import compile_locale, sha, signature, text_key
from srw64_native.profile import load_profile

ROOT = Path(__file__).resolve().parents[1]


class NativeCatalogTests(unittest.TestCase):
    def setUp(self):
        self.key = text_key(0, 42)
        self.source = {self.key: "名<G:0124><G:0124><STOP>次<END>"}
        self.hashes = {self.key: "a" * 64}
        self.locale = {"schema": "srw64.locale.v1", "locale": "en", "source_locale": "ja", "font": "Helvetica",
                       "entries": [{"key": self.key, "source_sha256": "a" * 64,
                                    "target": "Name <G:0124><G:0124><STOP>" + "long text " * 500 + "<BR>End<END>"}]}

    def test_text_identity_includes_table_and_rejects_truncation(self):
        self.assertNotEqual(text_key(0, 42), text_key(1, 42))
        for table, index in ((-1, 1), (100, 1), (0, 65536), (False, 1)):
            with self.assertRaises(ValueError):
                text_key(table, index)

    def test_native_length_and_linebreaks_are_free(self):
        self.assertEqual(len(compile_locale(self.locale, self.source, self.hashes)), 1)

    def test_barriers_and_parameters_cannot_change_segments(self):
        for target in ("<G:0124><STOP>x<END>", "<STOP><G:0124><G:0124><END>",
                       "<G:0124><G:0124><END>", "<G:0124><G:0124><STOP><STOP><END>"):
            with self.subTest(target=target), self.assertRaisesRegex(ValueError, "barriers or parameters"):
                doc = copy.deepcopy(self.locale)
                doc["entries"][0]["target"] = target
                compile_locale(doc, self.source, self.hashes)

    def test_stale_unknown_and_duplicate_translation_fail(self):
        for field, value in (("source_sha256", "b" * 64), ("key", "base:t01_00042")):
            doc = copy.deepcopy(self.locale)
            doc["entries"][0][field] = value
            with self.assertRaises(ValueError):
                compile_locale(doc, self.source, self.hashes)
        self.locale["entries"] *= 2
        with self.assertRaisesRegex(ValueError, "duplicate"):
            compile_locale(self.locale, self.source, self.hashes)

    def test_malformed_controls_are_rejected(self):
        for text in ("<STOP><END>x", "<BAD><END>", "<END><END>", "\f<END>", "\x00<END>"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                signature(text)

    def test_profile_axes_are_independent(self):
        path = ROOT / "config/recomp/profiles/play-profile.json"
        for locale in ("ja", "zh-Hans"):
            for images in ("original", "hd"):
                profile = load_profile(path, locale=locale, images=images)
                self.assertEqual(profile["baseline"], "srw64-jp-rev0")
                self.assertEqual(profile["presentation"]["model_5600"], "waterdrop")
                self.assertEqual(profile["presentation"]["images"], images)
                self.assertEqual(profile["presentation"]["locale"], locale)
        with self.assertRaisesRegex(ValueError, "not registered"):
            load_profile(path, locale="fr")


class NativeArtTests(unittest.TestCase):
    def test_pack_allowlist_excludes_fonts_and_checks_pixels(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pack = root / "input"
            pack.mkdir()
            (pack / "art.png").write_bytes(b"reviewed art")
            (pack / "font.png").write_bytes(b"Chinese font")
            db = {"configuration": {}, "textures": [
                {"hashes": {"rt64": "a" * 16}, "path": "art.png"},
                {"hashes": {"rt64": "b" * 16}, "path": "font.png"}]}
            (pack / "rt64.json").write_text(json.dumps(db))
            manifest = {"schema": "srw64.art-pack.v1", "locale": "neutral",
                        "source": {"path": "input", "manifest_sha256": sha((pack / "rt64.json").read_bytes())},
                        "textures": [{"hash": "a" * 16, "kind": "frame", "sha256": sha(b"reviewed art")}]}
            result = compile_art(root, manifest, root / "out")
            self.assertEqual(result["count"], 1)
            self.assertFalse((root / "out/font.png").exists())
            (pack / "art.png").write_bytes(b"changed art")
            with self.assertRaisesRegex(ValueError, "pixels changed"):
                compile_art(root, manifest, root / "failed")
            self.assertFalse((root / "failed").exists())
            manifest["locale"] = "zh-Hans"
            with self.assertRaisesRegex(ValueError, "language-neutral"):
                compile_art(root, manifest, root / "failed")

    def test_whole_portraits_are_copied_beside_the_pack(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pack = root / "input"
            pack.mkdir()
            (pack / "rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            faces = root / "faces"
            faces.mkdir()
            (faces / "portrait-9.png").write_bytes(b"whole portrait")
            index = {"schema": "srw64.portrait-images.v1", "size": 768, "source_size": 96,
                     "silhouette": {"palette": 609, "palette_fnv1a64": "0" * 16, "rgb": [41, 41, 41]},
                     "images": [{"image": 9, "palette": 309, "file": "portrait-9.png", "sha256": sha(b"whole portrait"),
                                 "pixels_fnv1a64": "1" * 16, "palette_fnv1a64": "2" * 16}]}
            (faces / "portraits.json").write_text(json.dumps(index))
            manifest = {"schema": "srw64.art-pack.v1", "locale": "neutral",
                        "source": {"path": "input", "manifest_sha256": sha((pack / "rt64.json").read_bytes())},
                        "textures": [],
                        "portraits": {"path": "faces", "manifest_sha256": sha((faces / "portraits.json").read_bytes())}}
            result = compile_art(root, manifest, root / "out")
            self.assertEqual(result["portraits"], 1)
            runtime = json.loads((root / "out/srw64-portraits-hd.json").read_text())
            self.assertEqual(runtime["images"][0]["file"], "portraits/portrait-9.png")
            self.assertEqual((root / "out/portraits/portrait-9.png").read_bytes(), b"whole portrait")
            (faces / "portrait-9.png").write_bytes(b"edited portrait")
            with self.assertRaisesRegex(ValueError, "Portrait pixels changed"):
                compile_art(root, manifest, root / "failed")
            self.assertFalse((root / "failed").exists())

    def test_whole_backgrounds_are_copied_beside_the_pack(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "input").mkdir()
            (root / "input/rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            folder = root / "backgrounds"
            folder.mkdir()
            (folder / "background-5470-5478.png").write_bytes(b"bright")
            index = {"schema": "srw64.background-images.v1", "size": [1920, 1440], "source_size": [320, 240],
                     "images": [{"image": 5470, "palette": 5478, "file": "background-5470-5478.png", "sha256": sha(b"bright")}]}
            (folder / "backgrounds.json").write_text(json.dumps(index))
            manifest = {"schema": "srw64.art-pack.v1", "locale": "neutral", "textures": [],
                        "source": {"path": "input", "manifest_sha256": sha((root / "input/rt64.json").read_bytes())},
                        "backgrounds": {"path": "backgrounds", "manifest_sha256": sha((folder / "backgrounds.json").read_bytes())}}
            self.assertEqual(compile_art(root, manifest, root / "out")["backgrounds"], 1)
            runtime = json.loads((root / "out/srw64-backgrounds-hd.json").read_text())
            self.assertEqual(runtime["images"][0]["file"], "backgrounds/background-5470-5478.png")
            (folder / "background-5470-5478.png").write_bytes(b"edited")
            with self.assertRaisesRegex(ValueError, "Background pixels changed"):
                compile_art(root, manifest, root / "failed")

    def test_host_images_land_at_their_own_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "input").mkdir()
            (root / "input/rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            folder = root / "host"
            (folder / "ew").mkdir(parents=True)
            (folder / "ew/pose.png").write_bytes(b"pose")
            index = {"schema": "srw64.host-images.v1", "images": [{"file": "ew/pose.png", "sha256": sha(b"pose")}]}
            (folder / "host-images.json").write_text(json.dumps(index))
            manifest = {"schema": "srw64.art-pack.v1", "locale": "neutral", "textures": [],
                        "source": {"path": "input", "manifest_sha256": sha((root / "input/rt64.json").read_bytes())},
                        "host_images": {"path": "host", "manifest_sha256": sha((folder / "host-images.json").read_bytes())}}
            self.assertEqual(compile_art(root, manifest, root / "out")["host_images"], 1)
            self.assertEqual((root / "out/ew/pose.png").read_bytes(), b"pose")
            runtime = json.loads((root / "out/srw64-host-images.json").read_text())
            self.assertEqual([row["file"] for row in runtime["images"]], ["ew/pose.png"])
            (folder / "ew/pose.png").write_bytes(b"edited")
            with self.assertRaisesRegex(ValueError, "Host image pixels changed"):
                compile_art(root, manifest, root / "failed")
            self.assertFalse((root / "failed").exists())

    def test_sprite_variants_are_copied_and_checked(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "input").mkdir()
            (root / "input/rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            folder = root / "sprites"
            folder.mkdir()
            row = {"scene": 4813, "atlas": 4853, "palette": 4856, "frame": 0, "file": "f0.png", "sha256": sha(b"a"),
                   "variants": ["f0-b.png", "f0-c.png"], "variants_sha256": [sha(b"b"), sha(b"c")]}
            for name, data in (("f0.png", b"a"), ("f0-b.png", b"b"), ("f0-c.png", b"c")):
                (folder / name).write_bytes(data)

            def compiled(row: dict, name: str) -> dict:
                (folder / "battle-sprites.json").write_text(json.dumps({"schema": "srw64.unit-extra-images.v1", "scale": 5, "images": [row]}))
                return compile_art(root, {"schema": "srw64.art-pack.v1", "locale": "neutral", "textures": [],
                                          "source": {"path": "input", "manifest_sha256": sha((root / "input/rt64.json").read_bytes())},
                                          "battle_sprites": {"path": "sprites", "manifest_sha256": sha((folder / "battle-sprites.json").read_bytes())}},
                                   root / name)
            compiled(row, "out")
            runtime = json.loads((root / "out/srw64-battle-sprites-hd.json").read_text())["images"][0]
            self.assertEqual(runtime["variants"], ["battle-sprites/f0-b.png", "battle-sprites/f0-c.png"])
            self.assertEqual((root / "out/battle-sprites/f0-c.png").read_bytes(), b"c")
            self.assertFalse((root / "out/srw64-battle-sequences.json").exists())
            with self.assertRaisesRegex(ValueError, "one digest each"):
                compiled({k: v for k, v in row.items() if k != "variants_sha256"}, "failed")
            (folder / "f0-c.png").write_bytes(b"edited")
            with self.assertRaisesRegex(ValueError, "Battle sprite pixels changed: f0-c.png"):
                compiled(row, "failed")
            self.assertFalse((root / "failed").exists())

    def test_battle_sequences_land_at_their_own_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "input").mkdir()
            (root / "input/rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            folder = root / "blast"
            (folder / "kill-mob").mkdir(parents=True)
            for k in (3, 5):
                (folder / f"kill-mob/k0{k}.png").write_bytes(b"%d" % k)

            def compiled(name: str, **changes) -> dict:
                row = {"name": "kill-mob", "layers": [{"scene": 4817, "atlas": 4854, "palette": 4857, "actor": 5},
                                                      {"scene": 4860, "atlas": 4855, "palette": 4858, "actor": 6}],
                       "growth_end": 26, "end": 37, "span": 384,
                       "pictures": [{"k": k, "file": f"kill-mob/k0{k}.png", "sha256": sha(b"%d" % k)} for k in (3, 5)], **changes}
                (folder / "battle-sequences.json").write_text(json.dumps({"schema": "srw64.battle-sequences.v1", "sequences": [row]}))
                return compile_art(root, {"schema": "srw64.art-pack.v1", "locale": "neutral", "textures": [],
                                          "source": {"path": "input", "manifest_sha256": sha((root / "input/rt64.json").read_bytes())},
                                          "battle_sequences": {"path": "blast", "manifest_sha256": sha((folder / "battle-sequences.json").read_bytes())}},
                                   root / name)
            self.assertEqual(compiled("out")["battle_sequences"], 2)
            self.assertEqual((root / "out/kill-mob/k05.png").read_bytes(), b"5")
            runtime = json.loads((root / "out/srw64-battle-sequences.json").read_text())
            self.assertEqual(runtime, json.loads((folder / "battle-sequences.json").read_text()))
            for changes, message in (({"layers": []}, "actors 5 and 6"), ({"end": 20}, "growth_end, end or span"), ({"pictures": []}, "ascending k"),
                                     ({"pictures": [{"k": 3, "file": "kill-mob/k09.png"}]}, "no picture kill-mob/k09.png"),
                                     ({"pictures": [{"k": 3, "file": "kill-mob/k03.png"}]}, "pixels changed: kill-mob/k03.png")):
                with self.assertRaisesRegex(ValueError, message):
                    compiled("failed", **changes)
            self.assertFalse((root / "failed").exists())

    def test_page_portraits_pick_base_or_silhouette(self):
        from PIL import Image
        with tempfile.TemporaryDirectory() as tmp:
            art = Path(tmp) / "art"
            (art / "portraits").mkdir(parents=True)
            face = Image.new("RGBA", (8, 8), (200, 150, 100, 0))
            face.paste((200, 150, 100, 255), (2, 2, 6, 6))
            face.save(art / "portraits/portrait-9.png")
            (art / "srw64-portraits-hd.json").write_text(json.dumps({
                "silhouette": {"palette": 609, "rgb": [41, 41, 41]},
                "images": [{"image": 9, "palette": 309, "file": "portraits/portrait-9.png"}]}))
            lookup = portrait_lookup(art, Path(tmp) / "pages")
            self.assertEqual(lookup(9, 309), str(art / "portraits/portrait-9.png"))
            self.assertIsNone(lookup(9, 392))
            self.assertIsNone(lookup(10, 310))
            filled = Image.open(lookup(9, 609)).convert("RGBA")
            self.assertEqual(filled.getpixel((3, 3)), (41, 41, 41, 255))
            self.assertEqual(filled.getpixel((0, 0))[3], 0)
            self.assertIsNone(portrait_lookup(Path(tmp) / "missing", Path(tmp) / "x")(9, 309))
