"""Pack the battle backgrounds' HD meshes for the host (docs/design/battle-background-hd.md).

The local generators leave, under assets/models/battle/ (not in the repository), a mesh per
model (meshes/NAME.npz) and the rows that put them in place of the originals
(rows/DOMAIN.json). Files are named by their content, so what several models share is
packed once. A row:

  resource, list       the original, and which of its display lists (none: its only one)
  records              only on these battle backgrounds; the row without them is for all others
  mesh, sheet          the mesh and the picture its cards and buildings take from
  water                [[x0, z0], [x1, z1], y]: a moving surface instead of a mesh; shore, mirror_rows, waters
  hidden               the list goes undrawn (its part is in another list's mesh)
  tone, alpha, haze, reach, glass, solid   see Model in src/host/native_marker.cpp
"""
from __future__ import annotations

import hashlib
import io
import json
import struct
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'assets/models/battle'
FINGERPRINT_BYTES = 256
OPTIONS = ('tone', 'alpha', 'haze', 'reach', 'glass', 'waters', 'mirror_rows', 'solid')
GROUND, WATER = 'ground.png', ('waves.png', None, 'wavelets.png')


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def fingerprint(data: bytes) -> int:
    value = 2166136261
    for byte in data[:FINGERPRINT_BYTES]:
        value = (value ^ byte) * 16777619 & 0xFFFFFFFF
    return value


def display_list(resource: bytes, wanted: int | None) -> int:
    """The descriptor of the list a row replaces: the one it names, or the model's only one
    (its only one that does not turn to the camera, where there are both)."""
    if wanted is not None:
        return wanted
    kinds = [struct.unpack_from('>I', resource, 12 + 12 * i)[0] for i in range(struct.unpack_from('>I', resource, 4)[0])]
    for kind in (0, 5):
        found = [i for i, k in enumerate(kinds) if k == kind]
        if len(found) > 1:
            break
        if found:
            return found[0]
    raise ValueError('a row must say which display list it replaces')


def quantize(values: np.ndarray) -> tuple[np.ndarray, float]:
    scale = max(float(np.abs(values).max()), 1e-6) / 32767
    return np.round(values / scale).astype('<i2'), scale


def pack_mesh(path: Path) -> tuple[bytes, bytes, list[float], dict]:
    """The host's 16-byte vertices (HdSceneryVS.hlsl), 16-bit indices and the scales."""
    a = np.load(path)
    p, uv, colour, material, triangles = a['p'], a['uv'], a['c'], a['m'], a['t']
    count = len(p)
    if not count or count > 65535 or not len(triangles) or triangles.min() < 0 or triangles.max() >= count:
        raise ValueError(f'invalid mesh {path.name}')
    if not all(np.isfinite(x).all() for x in (p, uv, colour, material)):
        raise ValueError(f'non-finite values in {path.name}')
    if not np.isin(material[:, 0], range(6)).all() or material[:, 1].min() < 0 or material[:, 1].max() > 1:
        raise ValueError(f'unknown material in {path.name}')
    out = np.zeros(count, dtype=[('p', '<i2', 3), ('m', 'u1', 2), ('uv', '<i2', 2), ('c', 'u1', 4)])
    out['p'], scale = quantize(p)
    for axis in (0, 1):
        values, factor = quantize(uv[:, axis])
        out['uv'][:, axis] = values
        scale = [*(scale if isinstance(scale, list) else [scale]), factor]
    out['m'][:, 0] = material[:, 0]
    out['m'][:, 1] = np.round(material[:, 1] * 255)
    out['c'][:, :3] = np.round(np.clip(colour[:, :3] * 127.5, 0, 255))
    out['c'][:, 3] = np.round(np.clip(colour[:, 3] * 255, 0, 255))
    return out.tobytes(), triangles.astype('<u2').tobytes(), scale, {'vertices_count': count, 'triangles': len(triangles)}


def rows(source: Path = SOURCE) -> list[dict]:
    found, seen = [], {}
    for path in sorted((source / 'rows').glob('*.json')):
        for row in json.loads(path.read_text()):
            for record in row.get('records', [None]):
                key = (row['resource'], row.get('list'), record)
                if key in seen:
                    raise ValueError(f'{key} is in both {seen[key]} and {path.name}')
                seen[key] = path.name
            found.append(row)
    if not found:   # a pack without them would show the originals, with nothing said
        raise ValueError(f'no battle background rows under {source}')
    return sorted(found, key=lambda row: 'records' not in row)   # the host takes the first that fits


def build(output: Path, table, triangle_commands, water_mesh, pack_textured, source: Path = SOURCE) -> list[dict]:
    """The manifest's entries; `output` gets the files they name."""
    from PIL import Image
    stored: dict = {}

    def store(data: bytes, suffix: str) -> str:
        name = f'scene.{digest(data)[:16]}.{suffix}'
        if name not in stored:
            stored[name] = digest(data)
            (output / name).write_bytes(data)
        return name

    pictures: dict = {}

    def picture(name: str | None) -> str:
        if name not in pictures:
            if name is None:   # a shore with nothing on it
                blank = io.BytesIO()
                Image.new('RGBA', (4, 4)).save(blank, 'PNG')
                pictures[name] = store(blank.getvalue(), 'png')
            else:
                pictures[name] = store((source / name).read_bytes(), 'png')
        return pictures[name]

    meshes: dict = {}
    entries, taken = [], set()
    for row in rows(source):
        original, _ = table.extract(row['resource'])
        listed = display_list(original, row.get('list'))
        for record in row.get('records', [None]):
            if (row['resource'], listed, record) in taken:
                raise ValueError(f"two rows for list {listed} of resource {row['resource']}, record {record}")
            taken.add((row['resource'], listed, record))
        entry = {'resource_id': row['resource'], 'name': row.get('mesh') or ('water' if 'water' in row else 'hidden'),
                 'list': listed, 'original_bytes': len(original), 'original_sha256': digest(original),
                 'fingerprint': fingerprint(original), 'triangle_commands': triangle_commands(original, listed),
                 **({'records': sorted(row['records'])} if 'records' in row else {}), **{k: row[k] for k in OPTIONS if k in row}}
        if row.get('hidden'):
            entry['shading'] = 'hidden'
        elif 'water' in row:
            mesh = water_mesh(row['water'])
            entry.update(shading='water', vertices=store(pack_textured(mesh), 'vertices.bin'),
                         indices=store(b''.join(struct.pack('<3H', *f) for f in mesh['faces']), 'indices.bin'),
                         pictures=[picture(row.get('shore') if name is None else name) for name in WATER],
                         vertices_count=len(mesh['positions']), triangles=len(mesh['faces']))
            entry.setdefault('mirror_rows', (0.0, -1.0, 1.0))
        else:
            if row['mesh'] not in meshes:
                vertices, indices, scale, counts = pack_mesh(source / 'meshes' / f"{row['mesh']}.npz")
                meshes[row['mesh']] = {'vertices': store(vertices, 'vertices.bin'), 'indices': store(indices, 'indices.bin'), 'scale': scale, **counts}
            entry.update(shading='scenery', pictures=[picture(GROUND), picture(row.get('sheet', 'nature.png'))], **meshes[row['mesh']])
        names = [entry[k] for k in ('vertices', 'indices') if k in entry] + entry.get('pictures', [])
        entry['sha256'] = {name: stored[name] for name in names}
        entries.append(entry)
    for resource, listed, record in taken:
        if record is not None and (resource, listed, None) not in taken:
            raise ValueError(f'resource {resource}, list {listed} has no row for the other backgrounds')
    return entries


def validate(entries: list[dict], directory: Path, table, triangle_commands) -> set:
    """The files the entries name, each checked against its hash once."""
    checked: dict = {}
    originals: dict = {}
    for entry in entries:
        for name, expected in entry['sha256'].items():
            path = directory / name
            if name not in checked:
                if path.parent != directory:
                    raise ValueError(f'scenery file outside the pack: {name}')
                checked[name] = digest(path.read_bytes())
            if checked[name] != expected:
                raise ValueError(f'scenery asset drift: {name}')
        if {entry.get('vertices'), entry.get('indices'), *entry.get('pictures', [])} - {None} != set(entry['sha256']):
            raise ValueError(f"scenery files unchecked for resource {entry['resource_id']}")
        if table is None:
            continue
        number = entry['resource_id']
        if number not in originals:
            originals[number], _ = table.extract(number)
        original = originals[number]
        if (len(original), digest(original), fingerprint(original)) != (entry['original_bytes'], entry['original_sha256'], entry['fingerprint']):
            raise ValueError(f'ROM resource {number} differs from the recorded original')
        if triangle_commands(original, entry['list']) != entry['triangle_commands']:
            raise ValueError('triangle command offsets differ')
    return set(checked)
