#!/usr/bin/env python3
"""Battle sprites the bound HD pack has no picture for, found offline (no game run, no render).

Every animation bank script (weapon, hit, reaction) lists its actors: a battle_scenes entry
(scene, atlas, palette) and a behaviour routine. The routines in src/host/battle_steps.hpp
`table` only move their actor to the scene resource k before or after its own (801C5700),
in the same atlas and palette, so the scenes an actor can show are its own and those k.
The `complex` routines compute their scene some other way; for them every scene resource
within COMPLEX_REACH of the actor's is listed as a possibility. Either way a routine stops short
of the next registered scene (another actor's), and the atlas and palette may move on with the
scene by up to FOLLOW_SHIFT: the first shift whose atlas holds every part of it is taken.

Each scene shown gives one key per frame its steps name that has parts (an empty frame draws
nothing). A key is covered when a layer of the art manifest holds it the way the host looks
it up (native_sprite.cpp): battle_sprites and unit_extras by (scene, atlas, palette, frame), or
any palette for rows marked any_palette; the units' poses by (scene, atlas, palette); the generic
beams (cutin_hd.BEAM_SCENES) are drawn by program.

    .venv/bin/python tools/hd_ai/battle_hd_gaps.py [--json OUT] [--observed scene-sprites.jsonl ...]

--observed checks the enumeration against runs' scene-sprites.jsonl: every key a run drew
(image or no image) should be in it.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'src'), str(ROOT)]
from srw64_native.battle_graphics import decode_atlas, parse_scene, read_animation_bank, read_triplets  # noqa: E402
from srw64_rom.resources import ResourceTable  # noqa: E402
from tools.hd_ai.cutin_hd import BEAM_SCENES, runtime_palette  # noqa: E402

COMPLEX_REACH = 12   # weapon 57's actors reach -12..+11 (docs/design/weapon-animation-survey.md §7.2)
FOLLOW_SHIFT = 3     # as cutin_hd.FOLLOW_ON_SHIFT
FIT_REACH = 40       # as cutin_hd.FOLLOW_ON_REACH


def behaviour_steps() -> tuple[dict[int, tuple[int, int]], set[int]]:
    text = (ROOT / 'src/host/battle_steps.hpp').read_text()
    table = {int(b): (int(x), int(y)) for b, x, y in re.findall(r'\{(\d+),(\d+),(\d+)\}', text.split('complex[]')[0])}
    complex_ = {int(n) for n in re.findall(r'\d+', text.split('complex[]={')[1].split('}')[0])}
    return table, complex_


def covered_index() -> tuple[set, set, set]:
    manifest = json.loads((ROOT / 'content/art/stage1-hd.json').read_text())
    keys, any_palette, poses = set(), set(), set()
    for layer, name in (('battle_sprites', 'battle-sprites.json'), ('unit_extras', 'unit-extras.json')):
        folder = ROOT / manifest[layer]['path']
        index = folder / name if (folder / name).exists() else next(folder.glob('*.json'))
        for r in json.loads(index.read_text())['images']:
            keys.add((r['scene'], r['atlas'], r['palette'], r['frame']))
            if r.get('any_palette'):
                any_palette.add((r['scene'], r['atlas'], r['frame']))
    units = ROOT / manifest['units']['path']
    for r in json.loads(next(units.glob('*.json')).read_text())['images']:
        poses.add((r['scene'], r['atlas'], r['palette']))
    return keys, any_palette, poses


def shown_triplets(rom: bytes):
    """(scene, atlas, palette) -> {'how', 'by'} for every scene a battle can show, and the
    scene parser it used (scene number -> Scene or None)."""
    table = ResourceTable(rom)
    triplets = read_triplets(rom, 'battle_scenes')
    steps, complex_ = behaviour_steps()
    registered = {t[0] for t in triplets if t[0]} | {t[0] for t in read_triplets(rom, 'unit_poses') if t[0]}
    parsed, sizes = {}, {}

    def scene(n):
        if n not in parsed:
            try:
                parsed[n] = parse_scene(table.extract(n)[0])
            except Exception:
                parsed[n] = None
        return parsed[n]

    def fits(s, a, p):
        if (a, p) not in sizes:
            try:
                sizes[a, p] = decode_atlas(table.extract(a)[0], runtime_palette(p, table.extract(p)[0]))[0].size
            except Exception:
                sizes[a, p] = None
        size = sizes[a, p]
        return bool(size) and all(q.s + q.w <= size[0] and q.t + q.h <= size[1] for parts in s.frames for q in parts)

    # (scene, atlas, palette) -> how it is reached: 'script' (named), 'steps' (a +k routine), 'complex' (a guess)
    shown: dict[tuple[int, int, int], dict] = {}
    for bank in ('weapon', 'hit', 'reaction'):
        for number, (_, script) in enumerate(read_animation_bank(rom, bank)):
            for actor in script.actors:
                s, a, p = triplets[actor.registry]
                if not s:
                    continue
                where = f'{bank} {number}'
                shown.setdefault((s, a, p), {'how': 'script', 'by': set()})['by'].add(where)
                reach = []
                if actor.behavior in steps:
                    before, after = steps[actor.behavior]
                    reach = [(k, 'steps') for k in range(-before, after + 1) if k]
                elif actor.behavior in complex_:
                    reach = [(k, 'complex') for k in range(-COMPLEX_REACH, COMPLEX_REACH + 1) if k]
                # A routine's reach is how far it can go; it stops short of the next registered
                # scene, another actor's (seen: 3976's actor shows 3977-3982, 3971's never 3972 in
                # its atlas). The atlas and palette may move on with it (3878/3141/3404 ->
                # 3880/3142/3405): the first shift whose atlas holds every part.
                for side in (1, -1):
                    for k, how in sorted((r for r in reach if (r[0] > 0) == (side > 0)), key=lambda r: abs(r[0])):
                        n = s + k
                        if n in registered:
                            break
                        other = scene(n)
                        if other is None:
                            break
                        shift = next((d for d in range(FOLLOW_SHIFT + 1) if fits(other, a + d, p + d)), None)
                        if shift is None:
                            continue
                        row = shown.setdefault((n, a + shift, p + shift), {'how': how, 'by': set()})
                        if how == 'steps' and row['how'] == 'complex':
                            row['how'] = 'steps'
                        row['by'].add(f'{where} (behaviour {actor.behavior}, {k:+d} from {s})')

    # Registered scenes no script names (the units' second poses the action routines put on
    # the main sprite, pictures code shows) and what follows them: the first shift whose atlas
    # holds the next unregistered scenes, up to the next registered one ('fit', a guess).
    for (s, a, p) in sorted({t for t in triplets if t[0]}):
        shown.setdefault((s, a, p), {'how': 'registered', 'by': {'battle_scenes'}})
        for n in range(s + 1, s + FIT_REACH + 1):
            if n in registered or n in BEAM_SCENES:
                break
            other = scene(n)
            if other is None:
                break
            shift = next((d for d in range(FOLLOW_SHIFT + 1) if fits(other, a + d, p + d)), None)
            if shift is not None and (n, a + shift, p + shift) not in shown:
                shown[n, a + shift, p + shift] = {'how': 'fit', 'by': {f'after registered {s}'}}

    return shown, scene


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--json', type=Path, help='write the gaps here')
    parser.add_argument('--observed', type=Path, nargs='*', default=[], help="runs' scene-sprites.jsonl to check against")
    args = parser.parse_args()
    rom = (ROOT / 'rom.z64').read_bytes()
    triplets = read_triplets(rom, 'battle_scenes')
    shown, scene = shown_triplets(rom)
    keys, any_palette, poses = covered_index()
    # A guessed pairing (complex, fit) whose scene has HD in another atlas or palette is most
    # likely the wrong pairing, the other being what the game draws (the Rose Bits 4174-4186,
    # the human evades 4967-4971): listed apart, not as gaps.
    with_hd = {k[0] for k in keys} | {k[0] for k in any_palette}
    gaps, enumerated, elsewhere = defaultdict(list), set(), set()
    for (s, a, p), row in shown.items():
        if s in BEAM_SCENES or (s, a, p) in poses:
            continue
        sc = scene(s)
        if sc is None:
            continue
        for frame in sorted({f for f, _ in sc.steps if f != 0xFF and f < len(sc.frames)}):
            enumerated.add((s, a, p, frame))
            if not sc.frames[frame]:
                continue
            if (s, a, p, frame) in keys or (s, a, frame) in any_palette:
                continue
            if row['how'] in ('complex', 'fit') and s in with_hd:
                elsewhere.add(s)
                continue
            gaps[(s, a, p)].append(frame)

    order = {'script': 0, 'registered': 1, 'steps': 2, 'complex': 3, 'fit': 4}
    rows = sorted(({'scene': s, 'atlas': a, 'palette': p, 'frames': f, 'how': shown[s, a, p]['how'],
                    'by': sorted(shown[s, a, p]['by'])[:4]} for (s, a, p), f in gaps.items()),
                  key=lambda r: (order[r['how']], r['scene']))
    for how in ('script', 'registered', 'steps', 'complex', 'fit'):
        own = [r for r in rows if r['how'] == how]
        print(f"{how}: {len(own)} scenes, {sum(len(r['frames']) for r in own)} frames without HD")
        for r in own:
            print(f"  {r['scene']}/{r['atlas']}/{r['palette']} frames {r['frames']}  <- {r['by'][0]}")
    print(f"guessed pairings of scenes with HD in another atlas or palette (not gaps): {len(elsewhere)}")
    if args.json:
        args.json.write_text(json.dumps(rows, indent=1, ensure_ascii=False) + '\n')
    # The runs also draw the units' poses (the main sprites, in no script) and the title's
    # scene sprites (below the battle registry's first scene): not this enumeration's.
    pose_triplets = {t for t in read_triplets(rom, 'unit_poses') if t[0]}
    first = min(s for s, _, _ in triplets if s)
    for path in args.observed:
        drawn = {(m['scene'], m['atlas'], m['palette'], m['frame']) for m in map(json.loads, path.open())
                 if m.get('kind') in ('image', 'no image') and 'scene' in m}
        drawn = {k for k in drawn if k[:3] not in pose_triplets and k[0] >= first and k[0] not in BEAM_SCENES}
        missing = sorted(drawn - enumerated)
        print(f"{path}: {len(drawn)} battle keys drawn, {len(missing)} not enumerated {missing[:40]}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
