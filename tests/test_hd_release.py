import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]


def load(name: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / f"tools/release/{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class UnitPoseIndexTests(unittest.TestCase):
    """compile_art copies the whole HD unit poses and unit_lookup finds them by triplet."""

    def test_units_section_is_copied_and_indexed(self):
        sys.path.insert(0, str(ROOT / "src"))
        from srw64_native.assets import compile_art, unit_lookup
        from srw64_native.catalog import sha
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "pack"
            source.mkdir()
            (source / "rt64.json").write_text(json.dumps({"configuration": {}, "textures": []}))
            poses = root / "poses"
            poses.mkdir()
            Image.new("RGBA", (16, 16), (1, 2, 3, 255)).save(poses / "unit-2216-1615-1911.png")
            index = {"schema": "srw64.unit-images.v1", "scale": 8, "recipe": "test",
                     "images": [{"scene": 2216, "atlas": 1615, "palette": 1911, "units": [3], "file": "unit-2216-1615-1911.png",
                                 "sha256": sha((poses / "unit-2216-1615-1911.png").read_bytes()), "width": 16, "height": 16}]}
            (poses / "units.json").write_text(json.dumps(index))
            manifest = {"schema": "srw64.art-pack.v1", "locale": "neutral", "textures": [],
                        "source": {"path": "pack", "manifest_sha256": sha((source / "rt64.json").read_bytes())},
                        "units": {"path": "poses", "manifest_sha256": sha((poses / "units.json").read_bytes())}}
            result = compile_art(root, manifest, root / "art")
            self.assertEqual(result["units"], 1)
            lookup = unit_lookup(root / "art")
            self.assertEqual(lookup(2216, 1615, 1911), str(root / "art" / "units/unit-2216-1615-1911.png"))
            self.assertIsNone(lookup(1, 2, 3))
            self.assertTrue((root / "art" / "units/unit-2216-1615-1911.png").exists())


class CompressHdTests(unittest.TestCase):
    def art(self, root: Path) -> Path:
        art = root / "art"
        (art / "portraits").mkdir(parents=True)
        (art / "backgrounds").mkdir()
        face = Image.new("RGBA", (64, 64), (200, 150, 100, 0))
        face.paste((90, 60, 30, 255), (16, 16, 48, 48))
        face.putpixel((15, 15), (90, 60, 30, 128))
        face.save(art / "portraits/portrait-9.png")
        Image.new("RGB", (32, 24), (10, 80, 160)).save(art / "backgrounds/background-5470-5478.png")
        (art / "srw64-portraits-hd.json").write_text(json.dumps({
            "schema": "srw64.portrait-images.v1", "silhouette": {"palette": 609, "rgb": [41, 41, 41]},
            "images": [{"image": 9, "palette": 309, "file": "portraits/portrait-9.png", "sha256": "x"}]}))
        (art / "srw64-backgrounds-hd.json").write_text(json.dumps({
            "schema": "srw64.background-images.v1",
            "images": [{"image": 5470, "palette": 5478, "file": "backgrounds/background-5470-5478.png", "sha256": "x"}]}))
        return art

    def test_portraits_split_into_jpeg_and_a_silhouette_alpha(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = self.art(Path(tmp))
            self.assertEqual(compress.compress(art), {"backgrounds": 1, "portraits": 1, "units": 0, "unit_extras": 0, "battle_sprites": 0, "battle_sequences": 0, "tactical_maps": 0,
                                                      "rt64_resaved": 0, "jpeg_quality": 92, "jpeg_subsampling": "4:2:0"})
            row = json.loads((art / "srw64-portraits-hd.json").read_text())["images"][0]
            self.assertEqual((row["file"], row["alpha"]), ("portraits/portrait-9.jpg", "portraits/portrait-9.alpha.png"))
            self.assertEqual(row["sha256"], compress.sha(art / row["file"]))
            self.assertFalse((art / "portraits/portrait-9.png").exists())
            alpha = Image.open(art / row["alpha"])
            self.assertEqual(alpha.mode, "LA")
            # The alpha is exact, and read as RGBA the file is the silhouette portrait.
            # (JPEG rings near the painted edge and 4:2:0 shares colour over 16x16
            # blocks; the block 16..31 lies inside the square.)
            self.assertEqual(alpha.convert("RGBA").getpixel((24, 24)), (41, 41, 41, 255))
            self.assertEqual(alpha.getpixel((15, 15))[1], 128)
            self.assertEqual(alpha.getpixel((0, 0))[1], 0)
            colour = Image.open(art / row["file"])
            self.assertEqual(colour.format, "JPEG")
            self.assertTrue(all(abs(a - b) <= 3 for a, b in zip(colour.getpixel((24, 24)), (90, 60, 30))))
            background = json.loads((art / "srw64-backgrounds-hd.json").read_text())["images"][0]
            self.assertEqual(background["file"], "backgrounds/background-5470-5478.jpg")
            self.assertEqual(Image.open(art / background["file"]).format, "JPEG")

    def test_page_portraits_use_the_alpha_file_as_silhouette(self):
        sys.path.insert(0, str(ROOT / "src"))
        bundle = load("prepare_hd_bundle")
        with tempfile.TemporaryDirectory() as tmp:
            art = self.art(Path(tmp))
            load("compress_hd").compress(art)
            self.assertEqual(bundle.page_portraits(art), {"9:309": "portraits/portrait-9.jpg", "9:609": "portraits/portrait-9.alpha.png"})

    def test_unit_poses_scale_to_six_times_and_split(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = Path(tmp)
            (art / "units").mkdir()
            pose = Image.new("RGBA", (32, 40), (120, 80, 40, 0))
            pose.paste((30, 60, 200, 255), (8, 8, 24, 32))
            pose.save(art / "units/unit-1-2-3.png")
            tall = Image.new("RGBA", (400, 1600), (120, 80, 40, 255))
            tall.save(art / "units/unit-4-5-6.png")
            (art / "srw64-units-hd.json").write_text(json.dumps({"schema": "srw64.unit-images.v1", "scale": 8, "images": [
                {"scene": 1, "atlas": 2, "palette": 3, "units": [0], "file": "units/unit-1-2-3.png", "sha256": "x", "width": 32, "height": 40},
                {"scene": 4, "atlas": 5, "palette": 6, "units": [1], "file": "units/unit-4-5-6.png", "sha256": "x", "width": 400, "height": 1600}]}))
            self.assertEqual(compress.compress_units(art), 2)
            index = json.loads((art / "srw64-units-hd.json").read_text())
            self.assertEqual((index["scale"], index["limit"]), (6, 1024))
            small, big = index["images"]
            self.assertEqual((small["file"], small["alpha"]), ("units/unit-1-2-3.jpg", "units/unit-1-2-3.alpha.png"))
            self.assertEqual((small["width"], small["height"]), (24, 30))  # 6/8 of the master
            self.assertEqual((big["width"], big["height"]), (256, 1024))  # the longer side capped first
            self.assertEqual(small["sha256"], compress.sha(art / small["file"]))
            self.assertFalse((art / "units/unit-1-2-3.png").exists())
            self.assertEqual(Image.open(art / small["file"]).format, "JPEG")
            alpha = Image.open(art / small["alpha"])
            self.assertEqual((alpha.mode, alpha.size), ("LA", (24, 30)))
            self.assertEqual(alpha.getpixel((0, 0))[1], 0)
            self.assertEqual(alpha.getpixel((12, 15))[1], 255)

    def test_unit_extra_frames_split_like_the_poses(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = Path(tmp)
            (art / "unit-extras").mkdir()
            Image.new("RGBA", (64, 48), (200, 30, 30, 255)).save(art / "unit-extras/2237-1636-2997-f0.png")
            (art / "srw64-unit-extras-hd.json").write_text(json.dumps({"schema": "srw64.unit-extra-images.v1", "scale": 8, "images": [
                {"scene": 2237, "atlas": 1636, "palette": 2997, "frame": 0, "file": "unit-extras/2237-1636-2997-f0.png",
                 "sha256": "x", "width": 64, "height": 48}]}))
            self.assertEqual(compress.compress_units(art, "srw64-unit-extras-hd.json"), 1)
            row = json.loads((art / "srw64-unit-extras-hd.json").read_text())["images"][0]
            self.assertEqual((row["file"], row["alpha"], row["frame"]), ("unit-extras/2237-1636-2997-f0.jpg", "unit-extras/2237-1636-2997-f0.alpha.png", 0))
            self.assertEqual((row["width"], row["height"]), (48, 36))

    def test_blast_variants_and_sequences_split_too(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = Path(tmp)
            for name, size in (("battle-sprites/f0", 48), ("battle-sprites/f0-b", 48), ("battle-sprites/f0-c", 48), ("kill-mob/k03", 1200)):
                (art / name).parent.mkdir(exist_ok=True)
                Image.new("RGBA", (size, size), (200, 90, 30, 128)).save(art / f"{name}.png")
            rows = [{"scene": 4813, "atlas": 4853, "palette": palette, "frame": 0, "file": "battle-sprites/f0.png", "sha256": "x",
                     "variants": ["battle-sprites/f0-b.png", "battle-sprites/f0-c.png"], "variants_sha256": ["x", "x"]} for palette in (1, 2)]
            (art / "srw64-battle-sprites-hd.json").write_text(json.dumps({"schema": "srw64.unit-extra-images.v1", "scale": 5, "images": rows}))
            (art / "srw64-battle-sequences.json").write_text(json.dumps({"schema": "srw64.battle-sequences.v1", "sequences": [
                {"name": "kill-mob", "span": 384, "pictures": [{"k": 3, "file": "kill-mob/k03.png", "sha256": "x", "grow": 1.1}]}]}))
            compress.compress_units(art, "srw64-battle-sprites-hd.json")
            self.assertEqual(compress.compress_sequences(art), 1)
            for row in json.loads((art / "srw64-battle-sprites-hd.json").read_text())["images"]:
                self.assertEqual(row["variants"], ["battle-sprites/f0-b.jpg", "battle-sprites/f0-c.jpg"])
                self.assertEqual(row["variants_sha256"], [compress.sha(art / name) for name in row["variants"]])
            picture = json.loads((art / "srw64-battle-sequences.json").read_text())["sequences"][0]["pictures"][0]
            self.assertEqual((picture["file"], picture["alpha"], picture["k"], picture["grow"]),
                             ("kill-mob/k03.jpg", "kill-mob/k03.alpha.png", 3, 1.1))
            self.assertEqual(picture["sha256"], compress.sha(art / picture["file"]))
            self.assertEqual(Image.open(art / picture["file"]).size, (1200, 1200))   # as large as it was made
            # The host finds a picture's alpha by its name (rgba_file.hpp): one beside each.
            for name in ("battle-sprites/f0-b", "battle-sprites/f0-c", "kill-mob/k03"):
                self.assertEqual(Image.open(art / f"{name}.alpha.png").getpixel((5, 5))[1], 128)
                self.assertFalse((art / f"{name}.png").exists())

    def test_the_steps_of_a_palette_animation_are_checked_copied_and_split(self):
        sys.path.insert(0, str(ROOT / "src"))
        from srw64_native.assets import copy_whole_images, whole_images
        from srw64_native.catalog import sha
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            pack, art = root / "pack", root / "art"
            pack.mkdir()
            art.mkdir()
            for name in ("f0", "f0-s0", "f0-s1"):
                Image.new("RGBA", (40, 40), (200, 90, 30, 128)).save(pack / f"{name}.png")
            digest = sha((pack / "f0.png").read_bytes())
            steps = [{"file": f"f0-s{k}.png", "sha256": digest, "colors": {"1": 0xF801 + k}} for k in (0, 1)]
            row = {"scene": 3895, "atlas": 1, "palette": 2, "frame": 0, "file": "f0.png", "sha256": digest, "margin": 14, "steps": steps}

            def read(row: dict):
                data = json.dumps({"schema": "s", "scale": 5, "images": [row]}).encode()
                (pack / "i.json").write_bytes(data)
                return whole_images(root, {"path": "pack", "manifest_sha256": sha(data)}, "i.json", "s", "Battle sprite")
            with self.assertRaisesRegex(ValueError, "needs its colors"):
                read({**row, "steps": [{**steps[0], "colors": {}}]})
            with self.assertRaisesRegex(ValueError, "pixels changed"):
                read({**row, "steps": [{**steps[0], "sha256": "0" * 64}]})
            copy_whole_images(*read(row), art, "battle-sprites", "srw64-battle-sprites-hd.json")
            compress.compress_units(art, "srw64-battle-sprites-hd.json")
            made = json.loads((art / "srw64-battle-sprites-hd.json").read_text())["images"][0]
            self.assertEqual((made["margin"], [s["colors"] for s in made["steps"]]), (14, [s["colors"] for s in steps]))
            self.assertEqual([s["file"] for s in made["steps"]], ["battle-sprites/f0-s0.jpg", "battle-sprites/f0-s1.jpg"])
            for step in made["steps"]:
                self.assertEqual(step["sha256"], compress.sha(art / step["file"]))
                self.assertTrue((art / step["file"]).with_suffix(".alpha.png").exists())

    def test_an_index_naming_files_outside_the_pack_is_refused(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            masters, art = Path(tmp) / "masters", Path(tmp) / "art"
            (masters / "map-000").mkdir(parents=True)
            art.mkdir()
            Image.new("RGB", (8, 8), (1, 2, 3)).save(masters / "map-000/base.png")
            (masters / "map-000/meta.json").write_text("{}")
            (masters / "tactical-maps.json").write_text(json.dumps({"maps": [{"folder": "map-000", "files": {}}]}))
            before = {p: p.read_bytes() for p in masters.rglob("*") if p.is_file()}
            for root in (str(masters), "../masters"):
                (art / "srw64-tactical-maps.json").write_text(json.dumps({"root": root}))
                with self.assertRaises(ValueError):
                    compress.compress_tactical_maps(art)
            self.assertEqual({p: p.read_bytes() for p in masters.rglob("*") if p.is_file()}, before)

    def test_rt64_textures_lose_an_opaque_alpha_only(self):
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = Path(tmp)
            opaque = Image.new("RGBA", (64, 64), (10, 20, 30, 255))
            opaque.putpixel((3, 3), (200, 100, 50, 255))
            opaque.save(art / "a.png", compress_level=0)
            clear = Image.new("RGBA", (64, 64), (10, 20, 30, 128))
            clear.save(art / "b.png", compress_level=0)
            (art / "rt64.json").write_text(json.dumps({"configuration": {}, "textures": [
                {"hashes": {"rt64": "a"}, "path": "a.png", "kind": "worldmap"},
                {"hashes": {"rt64": "b"}, "path": "b.png", "kind": "worldmap"}]}))
            self.assertEqual(compress.compress_rt64(art), 2)
            self.assertEqual(Image.open(art / "a.png").mode, "RGB")
            self.assertEqual(Image.open(art / "a.png").getpixel((3, 3)), (200, 100, 50))
            self.assertEqual(Image.open(art / "b.png").mode, "RGBA")
            self.assertEqual(Image.open(art / "b.png").getpixel((0, 0)), (10, 20, 30, 128))
            self.assertEqual(sorted(p.name for p in art.iterdir()), ["a.png", "b.png", "rt64.json"])

    def test_a_transparent_background_keeps_its_alpha_beside(self):
        """The battle skies' transparent rows: JPEG colour and an alpha PNG, as the unit poses."""
        compress = load("compress_hd")
        with tempfile.TemporaryDirectory() as tmp:
            art = self.art(Path(tmp))
            sky = Image.new("RGBA", (32, 24), (10, 80, 160, 255))
            sky.paste((0, 0, 0, 0), (0, 12, 32, 24))
            sky.save(art / "backgrounds/background-5470-5478.png")
            compress.compress_backgrounds(art)
            row = json.loads((art / "srw64-backgrounds-hd.json").read_text())["images"][0]
            self.assertEqual(row["file"], "backgrounds/background-5470-5478.jpg")
            alpha = Image.open(art / row["alpha"])
            self.assertEqual(alpha.mode, "LA")
            self.assertEqual(alpha.getchannel("A").getpixel((0, 0)), 255)
            self.assertEqual(alpha.getchannel("A").getpixel((0, 20)), 0)
            self.assertFalse((art / "backgrounds/background-5470-5478.png").exists())



class CutinPackTests(unittest.TestCase):
    """tools/hd_ai/cutin_hd.py keeps the pictures of `variants` when it writes a pack again."""

    def test_shared_and_extended_packs_keep_the_variants(self):
        sys.path[:0] = [str(ROOT), str(ROOT / "src")]
        from unittest.mock import patch
        from tools.hd_ai import cutin_hd
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            pack = root / "pack-v1"
            pack.mkdir()
            for name in ("4813-1-2-f0", "f0-b", "f0-c", "f0-s0", "stray"):
                (pack / f"{name}.png").write_bytes(name.encode())
            row = {"scene": 4813, "atlas": 1, "palette": 2, "frame": 0, "file": "4813-1-2-f0.png", "sha256": "0" * 64,
                   "variants": ["f0-b.png", "f0-c.png"], "variants_sha256": ["b", "c"], "steps": [{"file": "f0-s0.png", "sha256": "d", "colors": {"1": 1}}]}
            (pack / "battle-sprites.json").write_text(json.dumps({"images": [row, {**row, "palette": 3}]}))
            (root / "manifest.json").write_text(json.dumps({"battle_sprites": {"path": "pack-v1"}}))
            (root / "frames.json").write_text(json.dumps({"frames": [{**{k: row[k] for k in ("scene", "atlas", "palette", "frame")}, "set": "explosion"}]}))

            def pack_row(r: dict, folder: Path) -> dict:
                (folder / "4813-1-2-f0.png").write_bytes(b"new")
                return {k: r[k] for k in ("scene", "atlas", "palette", "frame")} | {"file": "4813-1-2-f0.png", "sha256": "1" * 64}
            with patch.multiple(cutin_hd, ROOT=root, OUT=root, MANIFEST=root / "manifest.json", pack_row=pack_row), patch("builtins.print"):
                cutin_hd.share(root / "shared", False)
                cutin_hd.extend(root / "replaced", False, ["explosion"], replace=True)
            for name in ("shared", "replaced"):
                rows = json.loads((root / name / "battle-sprites.json").read_text())["images"]
                self.assertEqual([r["variants"] for r in rows], [row["variants"]] * 2)
                self.assertEqual([r["variants_sha256"] for r in rows], [["b", "c"]] * 2)
                self.assertTrue((root / name / "f0-c.png").exists())
                self.assertFalse((root / name / "stray.png").exists())
                # A palette animation's steps go with the picture they were painted with: one packed afresh has none.
                self.assertEqual(sum("steps" in r for r in rows), 2 if name == "shared" else 1)
                self.assertTrue((root / name / "f0-s0.png").exists())


class HdVersionTests(unittest.TestCase):
    """The HD pack's own versions: a digest of its contents, and the next number for a changed pack."""

    def test_the_digest_follows_the_contents_only(self):
        bundle = load("prepare_hd_bundle")
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "art").mkdir()
            (folder / "art/a.jpg").write_bytes(b"one")
            first = bundle.content_sha256(folder)
            (folder / "hd.json").write_text("{}")
            (folder / "NOTICE.txt").write_text("notice")
            self.assertEqual(bundle.content_sha256(folder), first)
            (folder / "art/a.jpg").write_bytes(b"two")
            self.assertNotEqual(bundle.content_sha256(folder), first)
            (folder / "art/a.jpg").write_bytes(b"one")
            (folder / "art/a.jpg").rename(folder / "art/b.jpg")
            self.assertNotEqual(bundle.content_sha256(folder), first)

    def test_a_changed_pack_takes_the_next_number(self):
        release = load("build_release")
        self.assertEqual(release.next_hd_version(""), "1.0")
        self.assertEqual(release.next_hd_version("1.0"), "1.1")
        self.assertEqual(release.next_hd_version("1.9"), "1.10")
        self.assertEqual(release.next_hd_version("2.0.3"), "2.0.4")

    def test_versions_compare_as_numbers(self):
        key = load("build_release").version_key
        self.assertGreater(key("0.5.10"), key("0.5.9"))
        self.assertGreater(key("0.5.6"), key("0.5.5.1"))
        self.assertEqual(key("0.5.6"), key("0.5.6.0"))
        self.assertTrue(key(load("prepare_hd_bundle").NEEDS))


NODE = shutil.which("node")


def node_version() -> int:
    try:
        return int(subprocess.run([NODE, "--version"], capture_output=True, text=True).stdout.strip().lstrip("v").split(".")[0])
    except (OSError, ValueError, TypeError):
        return 0


@unittest.skipUnless(NODE and node_version() >= 23, "node 23 or later is needed")
class HdPacksOnOfferTests(unittest.TestCase):
    """The website's side (web/src/lib/hd-packs.ts): what stays on offer after a new pack."""

    def publish(self, *packs: dict) -> dict:
        script = ("import(process.argv[1]).then(({publishPack, packForOldPrograms}) => {"
                  "const packs = JSON.parse(process.argv[2]).reduce((listed, p) => publishPack(p, listed), []);"
                  "console.log(JSON.stringify({packs: packs.map((p) => p.version), old: packForOldPrograms(packs)?.version}))})")
        done = subprocess.run([NODE, "-e", script, (ROOT / "web/src/lib/hd-packs.ts").as_uri(), json.dumps(packs)],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)

    def test_old_programs_keep_the_last_pack_they_can_use(self):
        first, second = {"version": "1.5"}, {"version": "1.6", "needs": "0.5.6"}
        self.assertEqual(self.publish(first, second), {"packs": ["1.6", "1.5"], "old": "1.5"})
        # The same pack again (a release without a new one) changes nothing.
        self.assertEqual(self.publish(first, second, second), {"packs": ["1.6", "1.5"], "old": "1.5"})
        # One that needs no more takes its place; one that needs more leaves it to 0.5.6.
        self.assertEqual(self.publish(first, second, {"version": "1.7", "needs": "0.5.6"}), {"packs": ["1.7", "1.5"], "old": "1.5"})
        self.assertEqual(self.publish(first, second, {"version": "1.7", "needs": "0.5.10"}), {"packs": ["1.7", "1.6", "1.5"], "old": "1.5"})


if __name__ == "__main__":
    unittest.main()
