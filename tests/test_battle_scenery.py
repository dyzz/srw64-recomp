import struct
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'src')]
from models import build_native_models as models
from models import scenery


class Table:
    """Two resources with one display list of one triangle each."""
    def extract(self, number):
        head = struct.pack('>III', 1, 1, 0) + struct.pack('>III', 0, 0, 24)
        return head + bytes([5]) + bytes(7) + bytes([0xDF]) + bytes(7) + bytes([number]) * 300, None


class BattleSceneryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        base = Path(self.temporary.name).resolve()
        self.source, self.output = base / 'source', base / 'pack'
        for folder in (self.source / 'meshes', self.source / 'rows', self.output):
            folder.mkdir(parents=True)
        for name in ('ground.png', 'nature.png'):
            Image.new('RGBA', (4, 4), (len(name), 2, 3, 4)).save(self.source / name)
        self.mesh = {'p': np.array([[-500, 0, 0], [500, 0, 0], [0, 80, -300]], 'f4'), 'uv': np.array([[0, 0], [4, 0], [2, 1]], 'f4'),
                     'c': np.array([[1, 1, 1, 1]] * 3, 'f4'), 'm': np.array([[0, .5]] * 3, 'f4'), 't': np.array([[0, 1, 2]], 'i4')}
        np.savez(self.source / 'meshes/a.npz', **self.mesh)

    def build(self, rows):
        (self.source / 'rows/one.json').write_text(__import__('json').dumps(rows))
        return scenery.build(self.output, Table(), models.triangle_commands, models.water_mesh, models.pack_textured, self.source)

    def test_shared_meshes_are_packed_once_and_come_back(self):
        a, b = self.build([{'resource': 1, 'mesh': 'a'}, {'resource': 2, 'mesh': 'a', 'tone': [.5, .5, .6]}])
        self.assertEqual((a['vertices'], a['indices'], a['pictures']), (b['vertices'], b['indices'], b['pictures']))
        self.assertNotEqual(a['fingerprint'], b['fingerprint'])
        data = (self.output / a['vertices']).read_bytes()
        self.assertEqual(len(data), 3 * 16)
        x, y, z, material, parameter, u, v, *colour = struct.unpack_from('<3h2B2h4B', data, 32)
        for value, scale, expected in ((x, 0, 0), (y, 0, 80), (z, 0, -300), (u, 1, 2), (v, 2, 1)):
            self.assertAlmostEqual(value * a['scale'][scale], expected, delta=.01)
        self.assertEqual((material, parameter, colour), (0, 128, [128, 128, 128, 255]))
        files = scenery.validate([a, b], self.output, Table(), models.triangle_commands)
        self.assertEqual(files, {p.name for p in self.output.iterdir()})

    def test_water_and_hidden_rows(self):
        for name in ('waves.png', 'wavelets.png'):
            Image.new('RGBA', (4, 4)).save(self.source / name)
        water, hidden = self.build([{'resource': 1, 'water': [[-500, -300], [500, 900], 3]}, {'resource': 2, 'hidden': True}])
        self.assertEqual(len(water['pictures']), 3)
        self.assertEqual(len((self.output / water['indices']).read_bytes()), water['triangles'] * 6)
        self.assertEqual((hidden['shading'], hidden['sha256']), ('hidden', {}))

    def test_a_background_of_its_own_comes_before_the_general_row(self):
        rows = [{'resource': 1, 'mesh': 'a'}, {'resource': 1, 'mesh': 'a', 'records': [189, 188], 'tone': [.5, .4, .4]}]
        dusk, day = self.build(rows)
        self.assertEqual((dusk['records'], dusk['vertices']), ([188, 189], day['vertices']))
        self.assertNotIn('records', day)
        for wrong in (rows[1:], [*rows, {**rows[1], 'records': [189]}]):
            with self.assertRaises(ValueError):
                self.build(wrong)

    def test_a_pack_without_backgrounds_is_refused(self):
        with self.assertRaises(ValueError):
            self.build([])

    def test_two_rows_for_one_list_and_damaged_files_are_refused(self):
        with self.assertRaises(ValueError):
            self.build([{'resource': 1, 'mesh': 'a'}, {'resource': 1, 'mesh': 'a'}])
        entry, = self.build([{'resource': 1, 'mesh': 'a'}])
        (self.output / entry['indices']).write_bytes(b'other')
        with self.assertRaises(ValueError):
            scenery.validate([entry], self.output, Table(), models.triangle_commands)


if __name__ == '__main__':
    unittest.main()
