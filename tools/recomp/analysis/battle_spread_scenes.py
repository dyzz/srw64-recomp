#!/usr/bin/env python3
"""The battle scenes the wide spread treats specially (src/host/battle_spread_scenes.inc).

Read from the ROM's scene data, all frames of a scene together, so a scene is one thing for
the whole of its animation:

- beams: drawn to one side of where they stand (a beam, a burst's trace, a wire, a chain),
  at least 96 across, and long (twice as wide as tall) or 160 across (a burst of shots drawn
  as one tall picture from the gun, 3570).
  The spread places both their ends.
- backdrops: reach 120 to both sides and are 170 tall, the special moves' pictures that
  covered the original's screen. The spread enlarges them whole.
- strips: STRIPS, light that ran across the original's screen from edge to edge at the
  defender (thunder, the ribbon, the twin beam). The spread widens them, not their height.
- to the edge: TO_EDGE, beams whose far end stopped a few pixels inside the original's edge,
  where a television hid it. The spread carries that end to the picture's edge.

Everything else a weapon's script shows only moves. Run with --write after the rule changes
and look at the difference; add a scene by hand to EXTRA_* below when one is found by eye.
"""
from __future__ import annotations
import argparse
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "src"))
from srw64_rom.resources import ResourceTable  # noqa: E402
from srw64_native.battle_graphics import parse_scene, read_triplets  # noqa: E402

OUTPUT = ROOT / "src/host/battle_spread_scenes.inc"
EXTRA_BEAMS: set[int] = {3591,   # the scatter bazooka's burst, 153 across
                          # Wired pod tethers (ヴェスバー-type, weapon 411): bent wires running in from the
                          # original's edge, too tall for the rule; moved as points they stopped short of the picture's.
                          3631, 3640, 3641,
                          # Beams stopped at a barrier, their splash on the other side too long for the rule
                          # (the rest of their families meet it), and cones of light from the chest.
                          3560, 3586, 3677, 3712, 4377, 4021, 4112, 4211}
STRIPS: set[int] = {3585, 3713, 3714, 3929, 3930, 3935, 3936, 3955, 4592, 4593, 4597, 4604, 4605, 4609, 4610,
                    4614, 4615, 4620, 4624, 4625, 4838}
TO_EDGE: set[int] = {3588, 3625, 3628, 3651, 4021, 4112, 4481}
EXTRA_BACKDROPS: set[int] = set()
# Scenes a behaviour routine switches an actor to by number (801C5700 with the actor's scene + n),
# which no registry row names, so the loop over the registry never saw them: ドラゴンクロー's claw
# after 2909 (2910-2913) fell short of the defender, moved as a point while its parent 2909 was
# a beam. These are the ones seen drawn by a weapon's script in the battle viewer (2026-11-21,
# one weapon per parent scene, then all 466 playable weapons with the hit, destroyed, evaded and
# countered variants; docs/design/battle-spread-unit-actors.md §9). They are classified by the same
# rule. Candidates no weapon showed are left out until one does.
SWITCHED: set[int] = {
    2910, 2911, 2912, 2913, 3003, 3556, 3559, 3571, 3579, 3580, 3581, 3582, 3583, 3584,
    3588, 3595, 3604, 3625, 3628, 3634, 3635, 3636, 3637, 3638, 3639, 3642, 3643, 3644,
    3645, 3651, 3710, 3711, 3716, 3717, 3718, 3719, 3720, 3898, 3903, 3904, 3905, 3906,
    3908, 3909, 3910, 3911, 3912, 3913, 3914, 3915, 3916, 3927, 3928, 3933, 3934, 3944,
    3965, 3968, 3969, 3970, 3978, 3988, 4012, 4013, 4018, 4022, 4035, 4048, 4049, 4056,
    4057, 4058, 4060, 4063, 4064, 4065, 4066, 4067, 4068, 4069, 4070, 4071, 4073, 4074,
    4075, 4076, 4077, 4078, 4079, 4080, 4081, 4124, 4163, 4164, 4201, 4202, 4203, 4207,
    4210, 4376, 4404, 4405, 4406, 4407, 4482, 4524, 4525, 4526, 4590, 4591, 4603, 4607,
    4608, 4612, 4613, 4644, 4662, 4718, 4719, 4720, 4739, 4740, 4810, 4811, 4833, 4835,
    4836, 4839, 4841,
}
# Rigid weapon sprites held by the unit (behaviour 359). Their long barrels
# meet the geometric beam rule; the projectile has its own actor.
NOT_BEAMS: set[int] = {2515, 2534, 2536, 2559, 2585, 2666}
NOT_BACKDROPS: set[int] = set()


def extents(data: bytes):
    scene = parse_scene(data)
    if scene.vertex_mode > 1:
        return None
    xs, ys = [], []
    for frame, _ in scene.steps:
        if frame == 0xFF:
            continue
        for part in scene.frames[frame]:
            for v in range(4):
                x, y = struct.unpack_from(">2h", data, part.vertex_offset + v * 16)
                xs.append(x)
                ys.append(y)
    return (min(xs), max(xs), min(ys), max(ys)) if xs else None


def classify(rom: bytes):
    table = ResourceTable(rom)
    beams, backdrops = set(), set()
    for scene in sorted({s for s, _, _ in read_triplets(rom, "battle_scenes")} | SWITCHED):
        try:
            box = extents(table.extract(scene)[0])
        except Exception:
            continue
        if not box:
            continue
        left, right, width, height = max(0, -box[0]), max(0, box[1]), box[1] - box[0], box[3] - box[2]
        if min(left, right) >= 120 and height >= 170:
            backdrops.add(scene)
        elif width >= 96 and min(left, right) <= 0.25 * max(left, right) and (width >= 2 * height or width >= 160):
            beams.add(scene)
    return (beams | EXTRA_BEAMS) - NOT_BEAMS, (backdrops | EXTRA_BACKDROPS) - NOT_BACKDROPS


def render(beams, backdrops) -> str:
    def rows(values):
        values = sorted(values)
        return "\n".join("    " + ", ".join(map(str, values[i:i + 16])) + "," for i in range(0, len(values), 16))
    return ("// Generated by tools/recomp/analysis/battle_spread_scenes.py from the ROM's scene data; sorted.\n"
            f"inline constexpr uint16_t kBeamScenes[] = {{\n{rows(beams)}\n}};\n"
            f"inline constexpr uint16_t kBackdropScenes[] = {{\n{rows(backdrops)}\n}};\n"
            f"inline constexpr uint16_t kStripScenes[] = {{\n{rows(STRIPS)}\n}};\n"
            f"inline constexpr uint16_t kToEdgeScenes[] = {{\n{rows(TO_EDGE)}\n}};\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--rom", type=Path, default=ROOT / "rom.z64")
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    beams, backdrops = classify(args.rom.read_bytes())
    text = render(beams, backdrops)
    print(f"beams {len(beams)}, backdrops {len(backdrops)}")
    if args.write:
        OUTPUT.write_text(text)
    elif not OUTPUT.exists() or OUTPUT.read_text() != text:
        raise SystemExit(f"{OUTPUT.relative_to(ROOT)} is out of date")


if __name__ == "__main__":
    main()
