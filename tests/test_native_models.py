from pathlib import Path
import json
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
sys.path.insert(0, str(ROOT/'src'))
from models import build_native_models as models

# load_000A7EC0 (world-map overlay): VRAM 801C5670 is ROM 0xAAF30.
def overlay(vram):
    return 0xAAF30 + vram - 0x801C5670


class NativeModelPackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (ROOT/'rom.z64').exists():
            raise unittest.SkipTest('Local original ROM required for asset identity checks')
        cls.rom = (ROOT/'rom.z64').read_bytes()
        from srw64_rom.resources import ResourceTable
        cls.resource, _ = ResourceTable(cls.rom).extract(5591)

    def setUp(self):
        # The battle backgrounds go into every pack; their packing is test_battle_scenery's.
        patch = mock.patch.object(models.scenery, 'build', return_value=[])
        self.scenery = patch.start()
        self.addCleanup(patch.stop)

    def test_ra_cailum_is_world_map_vehicle_14(self):
        table = [struct.unpack_from('>H', self.rom, overlay(0x801C5670) + 2*i)[0] for i in range(25)]
        vehicles = [struct.unpack_from('>h', self.rom, overlay(0x801C5644) + 2*i)[0] for i in range(16)]
        pairs, offset = {}, overlay(0x801C560C)
        while (pair := struct.unpack_from('>hh', self.rom, offset))[0] != -1:
            pairs[pair[0]] = pair[1]; offset += 4
        self.assertEqual(vehicles[15], -1)               # why 3D72 takes its parameter mod 15
        self.assertEqual(table[vehicles[14]], 5591)      # 3D72 14
        self.assertEqual(table[pairs[69]], 5591)          # unit 69 ラー・カイラム, the default via ブライト
        self.assertEqual(table[15], 5600)                 # the story marker in the same table

    def test_triangle_commands_cover_the_whole_model(self):
        commands = models.triangle_commands(self.resource)
        self.assertEqual((len(commands), commands[0]), (105, 0x10A8))
        self.assertTrue(all(self.resource[c] in (0x05, 0x06) for c in commands))
        triangles = sum(1 if self.resource[c] == 0x05 else 2 for c in commands)
        self.assertEqual(triangles, 196)

    def test_pack_round_trip_and_drift(self):
        mesh = {'positions': [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]],
                'normals': [[0, 0, 1], [0, 0, 1], [0, 1, 0], [1, 0, 0]],
                'colors': [[255, 255, 255, 255]] * 4,
                'faces': [[0, 2, 1], [0, 1, 3], [0, 3, 2], [1, 2, 3]]}
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder)/'mesh.json'
            source.write_text(json.dumps(mesh))
            ra_cailum = next(m for m in models.MODELS if m['resource_id'] == 5591)
            table = [{**ra_cailum, 'mesh': source}]
            with mock.patch.object(models, 'MODELS', table):
                report = models.build(Path(folder)/'pack')
                self.assertEqual(report['models'][0]['triangles'], 4)
                self.scenery.assert_called_once()
                # No ROM bytes in the pack: the original is named by number and digest only.
                entry = json.loads((Path(folder)/'pack/manifest.json').read_text())['models'][0]
                self.assertEqual((entry['original_bytes'], entry['original_sha256']),
                                 (len(self.resource), models.digest(self.resource)))
                binaries = sorted(p.name for p in (Path(folder)/'pack').glob('*.bin'))
                self.assertEqual(binaries, ['5591.indices.bin', '5591.vertices.bin'])   # plates are PNGs we draw
                stray = Path(folder)/'pack/5591.reference.bin'
                stray.write_bytes(self.resource)
                with self.assertRaisesRegex(ValueError, 'unlisted files'):
                    models.validate(Path(folder)/'pack')
                stray.unlink()
                vertices = Path(folder)/'pack/5591.vertices.bin'
                self.assertEqual(len(vertices.read_bytes()), 4*models.STRIDE)
                data = bytearray(vertices.read_bytes()); data[0] ^= 1
                vertices.write_bytes(data)
                with self.assertRaisesRegex(ValueError, 'asset drift'):
                    models.validate(Path(folder)/'pack')
                source.write_text(json.dumps({**mesh, 'faces': [[0, 1, 4]]}))
                with self.assertRaisesRegex(ValueError, 'invalid face'):
                    models.build(Path(folder)/'pack')


    def test_plated_model_packs_its_plate_per_locale(self):
        if not models.FONT.exists():
            self.skipTest('fonts not prepared (tools/content/prepare_fonts.py)')
        mesh = {'positions': [[0, 0, 0], [1, 0, 0], [0, 1, 0]], 'normals': [[0, 0, 1]] * 3,
                'colors': [[255, 255, 255, 255]] * 3, 'faces': [[0, 1, 2]]}
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder)/'mesh.json'
            source.write_text(json.dumps(mesh))
            libra = next(m for m in models.MODELS if m['resource_id'] == 5590)
            with mock.patch.object(models, 'MODELS', [{**libra, 'mesh': source}]):
                models.build(Path(folder)/'pack')
                entry = json.loads((Path(folder)/'pack/manifest.json').read_text())['models'][0]
                self.assertEqual(len(entry['plate']['triangle_commands']), 8)   # frame and two lettering quads
                self.assertFalse(set(entry['plate']['triangle_commands']) & set(entry['triangle_commands']))
                self.assertEqual(entry['plate']['text'], {'ja': 'リーブラ', 'zh-Hans': '天秤座', 'en': 'Libra', 'ko': '리브라'})
                self.assertEqual(sorted(entry['plate']['textures']), sorted(models.PLATE_LOCALES))

    def test_axis_baked_atlas_round_trip_and_drift(self):
        from PIL import Image
        mesh = {'schema': 'srw64.native-mesh.v2', 'texture': 'texture.png',
                'positions': [[0, 0, 0], [1, 0, 0], [0, 1, 0]],
                'normals': [[0, 0, 1]] * 3, 'colors': [[255, 255, 255, 255]] * 3,
                'uvs': [[0.125, 0.25], [0.875, 0.25], [0.125, 0.75]], 'faces': [[0, 1, 2]]}
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            source = folder / 'mesh.json'
            source.write_text(json.dumps(mesh))
            Image.new('RGB', (4, 4), (62, 59, 44)).save(folder / 'texture.png')
            axis = next(m for m in models.MODELS if m['resource_id'] == 5598)
            with mock.patch.object(models, 'MODELS', [{**axis, 'mesh': source}]), mock.patch.object(models, 'BOARDS', {}):
                models.build(folder / 'pack')
                entry = json.loads((folder / 'pack/manifest.json').read_text())['models'][0]
                self.assertEqual((entry['shading'], entry['vertex_stride']), ('baked', 36))
                self.assertEqual(entry['display_list'], 1)
                vertex = struct.unpack_from('<8f4B', (folder / 'pack/5598.vertices.bin').read_bytes())
                self.assertEqual(vertex[6:8], (0.125, 0.25))
                texture = folder / 'pack' / entry['texture']
                self.assertEqual(texture.read_bytes(), (folder / 'texture.png').read_bytes())
                texture.write_bytes(texture.read_bytes() + b'\0')
                with self.assertRaisesRegex(ValueError, 'asset drift'):
                    models.validate(folder / 'pack')

    def test_ship_packs_the_shadow_it_throws(self):
        from PIL import Image
        # A deck of 20 x 40 units at height 2, its bow half as wide.
        mesh = {'positions': [[-10, 2, -20], [10, 2, -20], [5, 2, 20], [-5, 2, 20]], 'normals': [[0, 1, 0]] * 4,
                'colors': [[255, 255, 255, 255]] * 4, 'faces': [[0, 3, 2], [0, 2, 1]]}
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(models, 'BOARDS', {}):
            folder = Path(folder)
            (folder / 'mesh.json').write_text(json.dumps(mesh))
            argama = next(m for m in models.MODELS if m['resource_id'] == 5585)
            with mock.patch.object(models, 'MODELS', [{**argama, 'mesh': folder / 'mesh.json'}]):
                models.build(folder / 'pack')
                manifest = folder / 'pack/manifest.json'
                shadow = json.loads(manifest.read_text())['models'][0]['shadow']
                margin = 3 * models.SHADOW_BLUR
                for value, expected in zip(shadow['rect'] + [shadow['height']], [-13 - margin, -26 - margin, 13 + margin, 26 + margin, 2.6]):
                    self.assertAlmostEqual(value, expected)
                with Image.open(folder / 'pack' / shadow['picture']) as picture:
                    self.assertEqual((picture.mode, picture.size), ('L', (128, 128)))
                    self.assertGreater(picture.getpixel((64, 64)), 250)
                    self.assertLess(picture.crop((0, 0, 128, 1)).getextrema()[1], 8)      # fades out before its edge
                    self.assertGreater(picture.getpixel((32, 24)), 128)                  # the wide stern is at -z, the top row
                    self.assertLess(picture.getpixel((32, 104)), 64)
                # A pack from before the shadows is still good.
                data = json.loads(manifest.read_text())
                entry = data['models'][0]
                del entry['shadow'], entry['sha256'][entry.pop('shadow_picture')]
                (folder / 'pack' / shadow['picture']).unlink()
                manifest.write_text(json.dumps(data))
                models.validate(folder / 'pack')
                entry['shadow'] = shadow
                manifest.write_text(json.dumps(data))
                with self.assertRaisesRegex(ValueError, 'ship shadow'):
                    models.validate(folder / 'pack')

    def test_axis_and_fifth_luna_throw_no_shadow(self):
        mesh = {'positions': [[0, 0, 0], [1, 0, 0], [0, 1, 0]], 'normals': [[0, 0, 1]] * 3,
                'colors': [[255, 255, 255, 255]] * 3, 'faces': [[0, 1, 2]]}
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(models, 'BOARDS', {}), mock.patch.object(models, 'PLATES', {}):
            folder = Path(folder)
            (folder / 'mesh.json').write_text(json.dumps(mesh))
            table = [{**m, 'mesh': folder / 'mesh.json'} for m in models.MODELS if m['resource_id'] in (5598, 5607)]
            with mock.patch.object(models, 'MODELS', table):
                models.build(folder / 'pack')
            for entry in json.loads((folder / 'pack/manifest.json').read_text())['models']:
                self.assertEqual(entry['shading'], 'colour')   # Axis without a texture is vertex-coloured
                self.assertNotIn('shadow', entry)

    def test_space_region_plates_pack_without_a_mesh(self):
        if not models.FONT.exists():
            self.skipTest('fonts not prepared (tools/content/prepare_fonts.py)')
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(models, 'MODELS', []):
            report = models.build(Path(folder)/'pack')
            self.assertEqual(report['plates'], ['Space region: Side 3', 'Space region: Side 2', 'Space region: Side 5',
                                                'Space region: Side 7', 'Space region: Side 1', 'Space region: Side 6',
                                                'Space region: Sweetwater'])
            plates = json.loads((Path(folder)/'pack/manifest.json').read_text())['plates']
            self.assertEqual(plates[-1]['text'], {'ja': 'スウィートウォーター', 'zh-Hans': '甘泉', 'en': 'Sweetwater', 'ko': '스위트워터'})
            self.assertEqual(plates[4]['text'], {'ja': 'サイド1', 'zh-Hans': 'Side 1', 'en': 'Side 1', 'ko': '사이드 1'})
            commands = [c for p in plates for c in p['triangle_commands']]
            self.assertEqual((len(commands), len(set(commands))), (56, 56))   # 8 quads per board, none shared
            texture = Path(folder)/'pack'/plates[0]['textures']['zh-Hans']
            texture.write_bytes(texture.read_bytes() + b'\0')
            with self.assertRaisesRegex(ValueError, 'plate asset drift'):
                models.validate(Path(folder)/'pack')


class NamePlateTests(unittest.TestCase):
    def test_plate_names_come_from_the_term_tables(self):
        self.assertEqual(models.plate_names('リーブラ'), {'zh-Hans': '天秤座', 'en': 'Libra', 'ko': '리브라'})
        self.assertEqual(models.plate_names('アクシズ'), {'zh-Hans': '阿克西斯', 'en': 'Axis', 'ko': '액시즈'})
        self.assertEqual(models.plate_names('フィフス・ルナ')['en'], 'Fifth Luna')  # story terms only
        with self.assertRaisesRegex(ValueError, 'no term'):
            models.plate_names('存在しない名前')

    def test_plate_keeps_the_original_board(self):
        if not models.FONT.exists():
            self.skipTest('fonts not prepared (tools/content/prepare_fonts.py)')
        plate = models.render_plate('La Vie en Rose')
        k = models.PLATE_SCALE
        self.assertEqual(plate.size, (200 * k, 30 * k))
        self.assertEqual(plate.getpixel((k // 2, k // 2)), (0, 170, 0, 255))        # frame
        self.assertEqual(plate.getpixel((3 * k, 3 * k)), (0, 0, 0, 255))            # board
        self.assertTrue(any(plate.getpixel((x, 15 * k))[0] > 200 for x in range(0, 200 * k, 4)))  # lettering


if __name__ == '__main__':
    unittest.main()
