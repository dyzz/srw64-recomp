import argparse
import contextlib
import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'src')]
from tools.hd_ai import battle_sky_hd


class BattleSkyMergeTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name).resolve()
        self.folder('set', 'backgrounds.json', {1: b'page', 2: b'old sky'}, size=[1920, 1440], source_size=[320, 240])
        self.folder('a', 'skies.json', {2: b'sky a', 3: b'new sky'})
        self.folder('b', 'skies.json', {2: b'sky b'})

    def folder(self, name, index, pictures, **more):
        (self.base / name).mkdir()
        rows = []
        for image, data in pictures.items():
            (self.base / name / f'{image}.png').write_bytes(data)
            rows.append({'image': image, 'palette': 9, 'file': f'{image}.png', 'sha256': hashlib.sha256(data).hexdigest()})
        (self.base / name / index).write_text(json.dumps({**more, 'images': rows}))

    def merge(self, *skies, replace=True):
        out = self.base / 'out'
        with contextlib.redirect_stdout(io.StringIO()):
            battle_sky_hd.merge(argparse.Namespace(base=self.base / 'set', skies=[self.base / s for s in skies], output=out, replace=replace))
        rows = json.loads((out / 'backgrounds.json').read_text())['images']
        for row in rows:
            self.assertEqual(hashlib.sha256((out / row['file']).read_bytes()).hexdigest(), row['sha256'])
        return {row['image']: (out / row['file']).read_bytes() for row in rows}

    def test_a_later_folder_takes_the_place_of_an_earlier_one(self):
        self.assertEqual(self.merge('a', 'b'), {1: b'page', 2: b'sky b', 3: b'new sky'})

    def test_a_sky_the_set_has_is_refused_without_replace(self):
        with self.assertRaises(ValueError):
            self.merge('a', replace=False)
        self.assertFalse((self.base / 'out').exists())

    def test_a_sky_that_differs_from_its_index_is_refused(self):
        (self.base / 'a/3.png').write_bytes(b'changed')
        with self.assertRaises(ValueError):
            self.merge('a')


if __name__ == '__main__':
    unittest.main()
