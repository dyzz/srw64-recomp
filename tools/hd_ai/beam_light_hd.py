"""The weapons' beams as light: one material for every beam (docs/design/beam-effects.md).

Each frame is painted from the original frame itself: its own outline (stair steps made
curves), its own colours with the dither and steps averaged out. Over them energy filaments
and grains of light follow the beam and move on from frame to frame; what is brightest burns
white, light spills from it over the body in the beam's own colour, and the edge falls off
instead of ending in a drawn line. A thin glow reaches past the outline by up to MARGIN of the
original's pixels: the row's `margin`, which the host adds round the frame's parts
(native_sprite.cpp). Nothing else is added: no flash at the muzzle or the hit, and the frames,
their times and their sizes are the original's.

    .venv/bin/python tools/hd_ai/beam_light_hd.py --into assets/hd-ai/cutins/pack-vN [--bind] [--only 3624 ...] [--jobs 6]
    .venv/bin/python tools/hd_ai/beam_light_hd.py --sheet OUT.png [--only ...]    # the original beside it, nothing packed

A cone of light (CONES) is one still frame whose colours the game runs along it with a palette
animation: it is painted once for every step (the row's `steps`), the filaments and grains
moving on with the colours. Balls, sparks and lightning (GLOWS) take the light from their own
shape, and a drawn blade (BLADES) keeps today's clean strokes under the material.

A copy of the bound battle sprites pack (hard links for the rest) with a picture for every
frame of CHAINS in every palette its first scene is registered with, replacing rows of the
same name. `ahead` names the first scene, so the host reads a whole shot when it is set up.
"""
from __future__ import annotations

import argparse
import functools
import hashlib
import json
import multiprocessing
import os
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'src'), str(ROOT)]
from srw64_rom.resources import ResourceTable  # noqa: E402
from srw64_native.battle_graphics import decode_atlas, parse_scene, read_triplets, render_scene  # noqa: E402
from tools.hd_ai.beam_ramp_hd import silhouette  # noqa: E402
from tools.hd_ai.cutin_hd import MANIFEST, bind_pack, frame_key, runtime_palette, share_files  # noqa: E402
from tools.hd_ai.unit_extra_derive import PACK_SCALE  # noqa: E402

# A shot by the scene its script sets up: the atlas, and the scenes its routine moves the same
# actor on to, drawn with the same atlas and palette. Routine 118 plays N, then N+1 where it
# hits or N+2 where a barrier stops it; 149 (the lightning) N and N+1, then N+2 and N+3 or N+4
# and N+5; 120 and 287 N, then N+1 or N+2; 368 (the cones) N, then N+1.
CHAINS = {(3558, 3023): (3559, 3560), (3624, 3048): (3625, 3626), (3627, 3049): (3628, 3629),
          (3650, 3052): (3651, 3652), (3587, 3033): (3588, 3589), (3649, 3051): (), (3676, 3060): (3677,),
          (3612, 3045): (3613, 3614), (3661, 3056): (3662, 3663),
          (4809, 3027): (4810, 4811), (4809, 4807): (4810, 4811), (4375, 4371): (4376, 4377),
          (3709, 3079): (3710, 3711, 3712, 3713, 3714), (3715, 3080): (3716, 3717, 3718, 3719, 3720),
          (3573, 3032): (3579, 3580, 3581, 3582, 3583, 3584, 3585, 3586),
          # charges, muzzles, spreads
          (3540, 3010): (), (3541, 3011): (3542,), (3543, 3012): (), (3544, 3013): (), (3545, 3014): (), (3962, 3164): (),
          (3597, 3038): (), (3603, 3043): (3604,), (3894, 3144): (),
          # thunder, the ribbon, the ultimate beam, the wolf's ball
          (3925, 3152): (3926, 3927, 3928, 3929, 3930, 3937, 3938, 3939), (3931, 3152): (3932, 3933, 3934, 3935, 3936), (4589, 4587): (4590, 4591, 4592, 4593),
          (3954, 3161): (3955,), (4832, 4828): (4833, 4834, 4835, 4836, 4837, 4838, 4839, 4840, 4841), (4448, 4446): (4449, 4450, 4451, 4452),
          # the twin beam and the rainbow strips
          (4602, 4600): (4603, 4604, 4605), (4606, 4600): (4607, 4608, 4609, 4610), (4611, 4600): (4612, 4613, 4614, 4615),
          (4200, 3240): (4201, 4202, 4203, 4204, 4205), (4206, 3240): (4207, 4202, 4203, 4204, 4205),
          # cones
          (3895, 3144): (3896,), (3897, 3144): (3898,), (4047, 3194): (4048, 4049), (4021, 3180): (4022,), (4481, 3173): (4482,),
          (3943, 3153): (3944,), (4111, 3218): (4112,), (4596, 4594): (4597,), (4619, 4617): (4620,), (4624, 4622): (4625,), (4208, 3241): (4210, 4211), (4209, 3241): (4210,),
          (3963, 3164): (3965,), (3964, 3164): (3965,),
          # blades
          (3535, 3007): (3536,), (4714, 4711): (), (4094, 3210): (), (3780, 3122): (), (3769, 3114): (), (3764, 3109): (),
          (3549, 3017): (), (3551, 3017): (), (3760, 3105): ()}
KEPT = {3573}     # the bit itself, not its beam
GLOWS = {3540, 3541, 3542, 3543, 3544, 3545, 3962, 3597, 3603, 3604, 3894, 4606, 4611, 3954, 3955, *range(4448, 4453),
         *range(3581, 3585), *range(3715, 3721), *range(3925, 3940), *range(4589, 4594), *range(4602, 4606), *range(4832, 4842)}
BALLS = {3540, 3541, 3542, 3543, 3544, 3545, 3962, 3894, 4606, 4611, *range(4448, 4453),
         3925, 3926, 3931, 3932, 3937, 3938, 3939, 4589}        # whole in their frames: no side is cut
BLADE_SOURCE = 'assets/hd-ai/cutins/pack-v29'       # the last pack before this tool: the bound one has its pictures in their place
BLADES = {3535, 3536, 4714, 4094, 3780, 3769, 3764, 3549, 3551, 3760}
ROUND = {4714}              # a slash along a circle
# Where a cone's rays meet, in its frame's pixels.
CONES = {3895: (350, 2), 3896: (6, 152), 3897: (222, 2), 3898: (6, 152), 4047: (286, 2), 4048: (400, 2), 4049: (20, 2),
         4021: (222, 178), 4022: (2, 178), 4481: (232, 204), 4482: (-8, 204), 3943: (229, -12), 3944: (-3, -12), 4111: (226, -6), 4112: (18, -4),
         4596: (210, -30), 4597: (118, -6), 4619: (195, -40), 4620: (182, -30), 4624: (195, -24), 4625: (184, -20), 4208: (224, 188), 4209: (226, 2), 4210: (0, 188), 4211: (226, 0),
         3963: (190, 142), 3964: (150, 159), 3965: (3, 158)}
RAGGED = {*range(3895, 3899), *range(4047, 4050)}     # the Getter beams' torn sheath: every other cone has straight sides
# The palette animations (resources) the game plays on a scene: 80099C88 mode 1.
CYCLES = {3895: (0x1079,), 3897: (0x1079,), 3896: (0x107A,), 3898: (0x107A,), 4048: (0x108A,), 4049: (0x108B,),
          4021: (0x11CA,), 4481: (0x11CA,), 4022: (0x11CB,), 4482: (0x11CB,), 3943: (0x107C,), 4111: (0x107C,), 3944: (0x107D,), 4112: (0x107D,),
          4596: (0x11F6,), 4597: (0x11F7,), 4619: (0x120D,), 4620: (0x120D,), 4624: (0x1212,), 4625: (0x1212,), 4208: (0x109F,), 4209: (0x109F,), 4211: (0x109F,), 4210: (0x10A1,), 3894: (0x1078,),
          4200: (0x109F,), 4201: (0x109F,), 4206: (0x10A0,), 4207: (0x10A0,), **{scene: (0x109F, 0x10A0) for scene in range(4202, 4206)},
          **{scene: (0x1208,) for scene in range(4602, 4616)}}
STARTED = {0x109F: 4200, 0x10A0: 4206}      # whose animation it is, where a strip has two
STILL = {4047: 0x108A}      # drawn with these slots' colours, but never run
GREEN = {4595}              # its slots 7 to 11 hold placeholders until the animation starts
# The rifle's beam is mostly specks and thin lines: smoothed less.
CRISP = {3558, 3559, 3560}
S = PACK_SCALE
MARGIN = 14                 # the original's pixels round the frame's parts
PLAIN = .42                 # where a beam's own hue lies between dark and its core (heat)
LOOP = 720                  # the period of the filaments a palette animation carries round
FLOW = -60.                 # the filaments' travel a frame, HD pixels, toward the beam's head


# The original's frames.

@functools.lru_cache(1)
def rom() -> tuple[bytes, ResourceTable]:
    data = (ROOT / 'rom.z64').read_bytes()
    return data, ResourceTable(data)


def scene_frames(scene_id: int, atlas_id: int, palette_id: int, palette: bytes | None = None) -> dict[int, np.ndarray]:
    """The scene's shown frames, each cut to the box of its parts, as the host lays pictures: RGBA 0..1."""
    table = rom()[1]
    scene = parse_scene(table.extract(scene_id)[0])
    atlas, _ = decode_atlas(table.extract(atlas_id)[0], palette or runtime_palette(palette_id, table.extract(palette_id)[0]))
    images, (x0, y0) = render_scene(scene, atlas)[0], scene.bounds()[:2]
    out = {}
    for f in sorted({f for f, _ in scene.steps if f != 0xFF and scene.frames[f]}):
        parts = scene.frames[f]
        box = (min(p.x for p in parts) - x0, min(p.y for p in parts) - y0,
               max(p.x + p.w for p in parts) - x0, max(p.y + p.h for p in parts) - y0)
        out[f] = np.asarray(images[f].convert('RGBA').crop(box)).astype(np.float32) / 255
    return out


def cycle(resource: int, palette_id: int) -> tuple[int, int, list[tuple[dict[int, int], bytes]]]:
    """A palette animation: its first slot, how many, and each step's colours by slot with the
    palette they make. u8 steps, first slot, slots, a u8 time for each step, then for each slot
    its RGBA16 at every step (8009A418)."""
    table = rom()[1]
    data, palette = table.extract(resource)[0], table.extract(palette_id)[0]
    steps, first, slots = data[:3]
    out = []
    for step in range(steps):
        colours, made = {}, bytearray(palette)
        for slot in range(slots):
            at = 3 + steps + 2 * (slot * steps + step)
            colours[first + slot] = int.from_bytes(data[at:at + 2], 'big')
            made[8 + 2 * (first + slot):10 + 2 * (first + slot)] = data[at:at + 2]
        out.append((colours, bytes(made)))
    return first, slots, out


def slot_maps(scene_id: int, atlas_id: int, palette_id: int) -> dict[int, np.ndarray]:
    """The palette entry of every pixel of a scene's frames: drawn with entries for colours."""
    palette = rom()[1].extract(palette_id)[0]
    size = (len(palette) - 8) // 2
    entries = palette[:8] + b''.join((((i >> 5) << 11) | ((i & 31) << 6) | 1).to_bytes(2, 'big') for i in range(size))
    out = {}
    for f, frame in scene_frames(scene_id, atlas_id, palette_id, entries).items():
        z = np.round(frame * 255).astype(int)
        out[f] = ((z[..., 0] >> 3) << 5) | (z[..., 1] >> 3)
    return out


def luminance(c: np.ndarray) -> np.ndarray:
    return c[..., 0] * .299 + c[..., 1] * .587 + c[..., 2] * .114


def tone_peak(frames) -> float:
    """The brightest tone of a scene: a frame that fades stays as dark as the original's."""
    return float(max(np.percentile(luminance(f[..., :3])[f[..., 3] > 0], 97) for f in frames if (f[..., 3] > 0).any()))


def hue_level(frames) -> float:
    """How bright the beam's own hue is at full strength: about .3 for red, .9 for yellow."""
    c = np.concatenate([f[f[..., 3] > 0][:, :3] for f in frames])
    strength = c.max(-1) * (c.max(-1) - c.min(-1))
    top = c[strength >= np.percentile(strength, 90)].mean(0)
    if top.max() - top.min() < .15:                             # a grey beam: its tones are its luminance
        return PLAIN
    return float(luminance(top / max(top.max(), 1e-3)))


def heat(level: np.ndarray, own: float) -> np.ndarray:
    """A tone's place between dark (0) and the beam's white core (1). The luminance alone puts
    all of a yellow beam near its core: its own hue is moved down to where red's lies."""
    own = min(own, .97)
    if own <= PLAIN:
        return level
    return np.where(level < own, level * PLAIN / own, PLAIN + (level - own) * (1 - PLAIN) / (1 - own))


# Smoothing.

def enlarge(field: np.ndarray, sigma: float = 0) -> np.ndarray:
    h, w = field.shape[:2]
    def one(a):
        return np.asarray(Image.fromarray(a.astype(np.float32)).resize((w * S, h * S), Image.BICUBIC))
    big = np.stack([one(field[..., k]) for k in range(field.shape[2])], -1) if field.ndim == 3 else one(field)
    return ndimage.gaussian_filter(big, (sigma * S, sigma * S, 0)[:big.ndim]) if sigma else big


def filled(colour: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """The mask's colours carried out past its edge."""
    at = ndimage.distance_transform_edt(~mask, return_distances=False, return_indices=True)
    return colour[at[0], at[1]]


def body_colour(frame: np.ndarray, body: np.ndarray, sigma: float) -> np.ndarray:
    """The body's colours at the pack's scale, dither and steps averaged out inside it, the
    outermost pixel's own colour kept."""
    colour = frame[..., :3] * body[..., None]
    weight = ndimage.gaussian_filter(body.astype(np.float32), sigma)
    blurred = ndimage.gaussian_filter(colour, (sigma, sigma, 0)) / np.maximum(weight, 1e-4)[..., None]
    inside = ndimage.gaussian_filter(ndimage.binary_erosion(body).astype(np.float32), .6)[..., None]
    colour = np.where(body[..., None], colour * (1 - inside) * .5 + blurred * (1 - (1 - inside) * .5), 0)
    return enlarge(filled(colour, body), .55)


def wide_blur(a: np.ndarray, sigma: float) -> np.ndarray:
    """A wide blur at a half or a quarter of the size."""
    q = 4 if sigma > 10 else 2 if sigma > 4 else 1
    if q == 1:
        return ndimage.gaussian_filter(a, sigma)
    h, w = a.shape
    H, W = -(-h // q) * q, -(-w // q) * q
    small = np.pad(a, ((0, H - h), (0, W - w)), mode='edge').reshape(H // q, q, W // q, q).mean((1, 3))
    small = ndimage.gaussian_filter(small, sigma / q)
    return np.asarray(Image.fromarray(small.astype(np.float32)).resize((W, H), Image.BICUBIC))[:h, :w]


# The filaments: ridges of noise drawn out along x and bent by slower noise, tiling along x.

@functools.lru_cache(None)
def filaments(seed: int = 7, h: int = 256, w: int = 4096, bend: float = 1.) -> tuple[np.ndarray, np.ndarray]:
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)

    def noise(sy: float, sx: float) -> np.ndarray:
        n = ndimage.gaussian_filter(rng.normal(size=(h, w)).astype(np.float32), (sy, sx), mode=('reflect', 'wrap'))
        n -= n.mean()
        return n / (n.std() * 2)
    warp = (noise(40, 120) * 16 + noise(14, 45) * 5) * bend

    def bent(n: np.ndarray) -> np.ndarray:
        return ndimage.map_coordinates(n, [np.clip(yy + warp, 0, h - 1), xx], order=1, mode='grid-wrap')
    lines = 0
    for sy, sx, power, weight in ((9, 150, 5, 1.), (4.5, 90, 7, .75), (2.2, 60, 6, .4)):
        ridge = np.clip(1 - np.abs(bent(noise(sy, sx))) * 1.3, 0, 1) ** power
        lines = lines + weight * ridge * np.clip(.35 + noise(20, 110) * .9, 0, 1.2)
    soft = bent(noise(18, 70))
    return (lines / np.percentile(lines, 99.5)).clip(0, 1.2).astype(np.float32), soft.astype(np.float32)


def sample(texture: np.ndarray, u: np.ndarray, v: np.ndarray) -> np.ndarray:
    return ndimage.map_coordinates(texture, [np.clip((v + 1) / 2, 0, 1) * (texture.shape[0] - 1), u % texture.shape[1]],
                                   order=1, mode='grid-wrap')


def material(rgb, cover, u, v, textures, line=.75, deep=.9, core=.80, white=.95, lines_v=1., peak=None, pale=PLAIN,
             veil=0., glow=(1., 1., 1.)) -> np.ndarray:
    """The smooth original colours as a beam: between the filaments the colour deepens along its
    own hue (a power, never toward grey), the filaments lift it, only the brightest turns white.
    `veil`: a flat white area takes the colour `glow` between its filaments."""
    lines, soft = textures
    rgb = np.clip(rgb, 0, 1)
    level = luminance(rgb)
    level = np.clip(level / max(peak or np.percentile(level[cover > .5], 98), .05), 0, 1)
    level = heat(level, pale)
    f = np.clip(sample(lines, u, v * lines_v), 0, 1)
    s = np.clip(sample(soft, u * .6 + 900, v * lines_v) * .5 + .5, 0, 1)
    d = deep * np.clip(level * 1.6, 0, 1) * (1 - np.clip((level - core) / (1 - core), 0, 1) * .8) * (1 - s) * (1 - f)
    high, low = rgb.max(-1), rgb.min(-1)
    saturation = (high - low) / np.maximum(high, 1e-3)
    chroma = (high[..., None] - rgb) / np.maximum(high - low, 1e-3)[..., None]
    out = (high * (1 - .10 * d))[..., None] * (1 - chroma * (1 - (1 - saturation) ** (1 + 1.5 * d))[..., None])
    tint = 1 - (1 - rgb / np.maximum(rgb.max(-1, keepdims=True), 1e-3)) * .42
    out = out + (tint - out) * np.clip(f * line * level ** .8, 0, .9)[..., None]
    k = np.clip((level + .10 * (f - .3) - core) / (1 - core), 0, 1)
    out = out + (1 - out) * (k * k * (3 - 2 * k) * white)[..., None]
    if veil:
        flat = np.clip((low - .72) / .2, 0, 1) * (1 - f) * (.35 + .65 * (1 - s)) * veil
        out = out * (1 - flat[..., None] * (1 - np.asarray(glow)))
    return np.clip(out, 0, 1)


# The grains of light.

def scatter(seed: int, n: int) -> tuple:
    """Place along, place across (toward the middle, in loose clusters), size, a second draw, speed."""
    rng = np.random.default_rng(seed)
    m = max(n // 9, 3)
    c = rng.integers(0, m, n)
    along, across = rng.random(m), rng.random(m) * 1.7 - .85
    loose = rng.random(n) < .45
    a = np.where(loose, rng.random(n), (along[c] + rng.normal(size=n) * .028) % 1)
    b = np.where(loose, rng.random(n) * 2 - 1, np.clip(across[c] + rng.normal(size=n) * .16, -1, 1))
    z = rng.random(n)
    z = np.where(z > .93, .75 + .5 * rng.random(n), z ** 3 * .42)
    speed = np.where(loose, rng.integers(1, 4, n), 1 + c % 3)
    return a, b, z, rng.random(n), speed


def splat(h: int, w: int, grains: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Grains (x, y, radius, length, direction, brightness): their light, and a wider halo."""
    light, halo = np.zeros((h, w), np.float32), np.zeros((h, w), np.float32)
    for x, y, r, length, turn, bright in grains:
        k = int(max(r * 3.4, length * 1.6 + r * 2)) + 2
        x0, x1, y0, y1 = max(int(x) - k, 0), min(int(x) + k + 1, w), max(int(y) - k, 0), min(int(y) + k + 1, h)
        if x0 >= x1 or y0 >= y1:
            continue
        yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        dx, dy = xx - x, yy - y
        a, q = dx * np.cos(turn) + dy * np.sin(turn), -dx * np.sin(turn) + dy * np.cos(turn)
        tail = np.where(a < 0, length, r)                       # a round head, the light drawn out behind it
        at = np.s_[y0:y1, x0:x1]
        light[at] = np.maximum(light[at], bright * np.exp(-(q / r) ** 2 - (a / tail) ** 2))
        halo[at] = np.maximum(halo[at], bright * np.exp(-(q / (r * 2.6)) ** 2 - (a / (tail + r * 1.8)) ** 2))
    return light, halo


def with_grains(out: np.ndarray, rgb: np.ndarray, cover: np.ndarray, grains: np.ndarray) -> np.ndarray:
    """Grains inside the outline, where the light is; the colour deepens round each, so they
    read on pale beams too."""
    grains = np.array(grains, np.float32)
    if not len(grains):
        return out
    h, w = cover.shape
    xi, yi = np.clip(grains[:, 0].astype(int), 0, w - 1), np.clip(grains[:, 1].astype(int), 0, h - 1)
    depth = ndimage.distance_transform_edt(np.pad(cover > .5, 1, mode='edge'))[1:-1, 1:-1]
    grains[:, 5] *= np.clip(depth[yi, xi] / (grains[:, 2] * 2.2) - .35, 0, 1)
    level = luminance(rgb)
    grains[:, 5] *= np.clip(level[yi, xi] / max(np.percentile(level[cover > .5], 70), .05) * 1.25 - .25, 0, 1)
    light, halo = splat(h, w, grains[grains[:, 5] > .05])
    high = out.max(-1, keepdims=True)
    hue = rgb / np.maximum(rgb.max(-1, keepdims=True), 1e-3)
    ink = np.clip(halo * (1 - light), 0, 1)[..., None] * .42
    out = out * (1 - ink) + np.clip(np.minimum(out, (1 - (1 - hue) * 1.35) * high), 0, 1) * ink
    glow = 1 - (1 - hue) * .22
    return np.clip(out + (glow - out) * np.clip(light * 1.15, 0, 1)[..., None] * (glow > out), 0, 1)


# A beam's frame.

def split_specks(frame: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The body, and the specks of up to three pixels a beam breaks up into."""
    solid = frame[..., 3] > 0
    labels, count = ndimage.label(solid, np.ones((3, 3)))
    single = solid & (np.bincount(labels.ravel(), minlength=count + 1)[labels] <= 3)
    return solid & ~single, single


def spark(frame: np.ndarray, single: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The specks as round sparks in their own cells: coverage and colour."""
    h, w = single.shape
    yy, xx = np.mgrid[0:h * S, 0:w * S].astype(np.float32)
    r = np.hypot(yy % S - (S - 1) / 2, xx % S - (S - 1) / 2) / (S / 2)
    colour = np.kron(frame[..., :3], np.ones((S, S, 1)))
    cover = np.where(np.kron(single, np.ones((S, S), bool)), np.clip((1.1 - r) * 2.2, 0, 1), 0)
    return cover, colour + (1 - colour) * (np.clip(1 - r * 1.7, 0, 1) * .95)[..., None]


def centre_line(body: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """The beam's middle and half thickness in each column, HD pixels: the longest solid run of
    the column, not the ring round the muzzle."""
    mask = enlarge(body.astype(np.float32), .4) > .5
    h, w = mask.shape
    xs = np.nonzero(mask.any(0))[0]
    if not len(xs):
        return np.full(w, h / 2.), np.full(w, h / 2.)
    middle, top, bottom = np.median(np.nonzero(mask)[0]), np.zeros(w), np.zeros(w)
    for x in xs:
        runs = ndimage.find_objects(ndimage.label(mask[:, x])[0])
        run = max(runs, key=lambda q: (q[0].stop - q[0].start) - .5 * abs((q[0].stop + q[0].start) / 2 - middle))[0]
        top[x], bottom[x] = run.start, run.stop
    top, bottom = np.interp(np.arange(w), xs, top[xs]), np.interp(np.arange(w), xs, bottom[xs])
    return (ndimage.uniform_filter1d((top + bottom) / 2, 7 * S, mode='nearest'),
            ndimage.uniform_filter1d(np.maximum((bottom - top) / 2, 1.), 7 * S, mode='nearest'))


def beam(frame: np.ndarray, shift: float, peak: float, pale: float, soften: float | None = None, turn: float | None = None, **look) -> np.ndarray:
    """`turn`: how far round a palette animation is, 0..1, for a picture that must close its loop."""
    body, single = split_specks(frame)
    spark_cover, spark_rgb = spark(frame, single)
    if not body.any():
        return np.dstack([spark_rgb, spark_cover]).astype(np.float32)
    thick = np.percentile(ndimage.distance_transform_edt(np.pad(body, 1))[1:-1, 1:-1][body], 95)     # half, the original's pixels
    cover, rgb = silhouette(body), body_colour(frame, body, soften or float(np.clip(thick * .13, .35, 1.5)))
    h, w = cover.shape
    middle, half = centre_line(body)
    v = (np.arange(h)[:, None] - middle[None]) / half[None]
    u = np.broadcast_to(np.arange(w)[None] * 1.0 + shift, (h, w))
    textures = filaments() if turn is None else filaments(5, 420, LOOP, .12)
    out = material(rgb, cover, u if turn is None else u + turn * LOOP, v, textures, lines_v=float(np.clip(thick / 16, .22, 1)), peak=peak, pale=pale, **look)
    a, b, z, q, speed = scatter(3, int(w / S * np.clip(thick / 16, .35, 1.3) * 1.5))
    x = (a * w - shift * (.75 + .35 * speed) - (turn or 0) * np.minimum(speed, 2) * w) % w
    xi = x.astype(int)
    r = (1.35 + 4.6 * z) * float(np.clip(thick / 14, .5, 1.15))
    out = with_grains(out, rgb, cover, np.c_[x, middle[xi] + b * .9 * half[xi], r, r * (1.6 + 4.5 * q),
                                             np.arctan(np.gradient(middle)[xi]), np.clip(.55 + .35 * q + .3 * z, 0, 1)])
    out = np.where((spark_cover > cover)[..., None], spark_rgb, out)
    return np.dstack([out, np.maximum(cover, spark_cover)]).astype(np.float32)


def cone(frame: np.ndarray, apex: tuple[float, float], inner: np.ndarray | None, peak: float, turn: float, pale=PLAIN, veil=0., glow=(1., 1., 1.), white=.55, straight=False) -> np.ndarray:
    """`inner`: the pixels of the colours that run along the cone; the rest (the dark outline, a
    ragged sheath) keeps its own drawing. None: flat facets, kept as facets. `straight`: its
    sides are straight lines, so their stair steps are averaged into one."""
    solid = frame[..., 3] > 0

    def smooth_mask(mask: np.ndarray) -> np.ndarray:
        if straight:
            return np.clip((enlarge(np.pad(mask, 9, mode='edge').astype(np.float32), 2.4)[9 * S:-9 * S, 9 * S:-9 * S] - .5) * 7 + .5, 0, 1)
        return silhouette(np.pad(mask, 3, mode='edge'))[3 * S:-3 * S, 3 * S:-3 * S]
    h, w = solid.shape
    cover, base = smooth_mask(solid), enlarge(filled(frame[..., :3] * solid[..., None], solid), .5)
    if inner is not None and inner.any():
        k = smooth_mask(inner)[..., None]
        run = enlarge(filled(one_gradient(frame, inner), inner), 1.) * k
        rest = solid & ~inner
        base = run + (enlarge(filled(frame[..., :3], rest), .8) * (1 - k) if rest.any() else base * (1 - k))
    rgb = np.clip(base, 0, 1)
    yy, xx = np.mgrid[0:h * S, 0:w * S].astype(np.float32)
    ax, ay = apex[0] * S, apex[1] * S
    r, turned = np.hypot(xx - ax, yy - ay), np.arctan2(yy - ay, xx - ax)
    on = cover > .5
    far = on & (r > r.max() * .3)
    middle = np.arctan2(np.sin(turned[far]).mean(), np.cos(turned[far]).mean())
    across = (turned - middle + np.pi) % (2 * np.pi) - np.pi
    a0, a1 = np.percentile(across[far], [.5, 99.5])
    v = (across - (a0 + a1) / 2) / ((a1 - a0) / 2)
    out = material(rgb, cover, r * .42 - turn * LOOP, v, filaments(5, 420, LOOP, .12), peak=peak, core=.9, white=white, pale=pale, veil=veil, glow=glow)
    reach = float(r[on].max())
    a, b, z, q, speed = scatter(9, int(np.clip(on.sum() / S / S / 34, 120, 900)))
    rr = np.sqrt((a + np.minimum(speed, 2) * turn) % 1) * reach
    tt = middle + (a0 + a1) / 2 + b * .97 * (a1 - a0) / 2
    size = (1.8 + 6 * z) * np.clip(rr / reach * 1.3, .35, 1.1)
    grains = np.c_[ax + rr * np.cos(tt), ay + rr * np.sin(tt), size, size * (2 + 4.5 * q), tt, np.clip(.5 + .35 * q + .3 * z, 0, 1)]
    return np.dstack([with_grains(out, rgb, cover, grains), cover]).astype(np.float32)


def one_gradient(frame: np.ndarray, inner: np.ndarray) -> np.ndarray:
    """A cone's flat bands as one gradient: wide bands are smoothed more than narrow ones."""
    colour = frame[..., :3] * inner[..., None]

    def blur(sigma: float) -> np.ndarray:
        weight = ndimage.gaussian_filter(inner.astype(np.float32), sigma)
        return ndimage.gaussian_filter(colour, (sigma, sigma, 0)) / np.maximum(weight, 1e-4)[..., None]
    levels, edge = np.round(frame[..., :3] * 255).astype(int), np.zeros(inner.shape, bool)
    edge[:-1] |= (np.diff(levels, axis=0) != 0).any(-1)
    edge[:, :-1] |= (np.diff(levels, axis=1) != 0).any(-1)
    far = ndimage.gaussian_filter(ndimage.distance_transform_edt(~(edge & inner)), 3)       # to the next step of colour
    out = blur(1.)
    for sigma in (2.5, 5, 9, 15, 24):
        k = np.clip((ndimage.maximum_filter(far, int(sigma * 2) | 1) - sigma * .45) / (sigma * .4), 0, 1)
        k = ndimage.gaussian_filter(k, sigma * .6)[..., None]
        out = out * (1 - k) + blur(sigma) * k
    return out


def glow_body(frame: np.ndarray, shift: float, peak: float, pale: float, **look) -> np.ndarray:
    """A ball, a burst, a bolt: the filaments run out from its middle, where it is thick enough
    to show them, and the grains with them."""
    body, single = split_specks(frame)
    spark_cover, spark_rgb = spark(frame, single)
    if not body.any():
        return np.dstack([spark_rgb, spark_cover]).astype(np.float32)
    thick = np.percentile(ndimage.distance_transform_edt(np.pad(body, 1))[1:-1, 1:-1][body], 95)
    cover, rgb = silhouette(body), body_colour(frame, body, float(np.clip(thick * .13, .35, 1.5)))
    h, w = cover.shape
    ys, xs = np.nonzero(cover > .5)
    if not len(xs):
        return np.dstack([spark_rgb, np.maximum(cover, spark_cover)]).astype(np.float32)
    cx, cy = xs.mean(), ys.mean()
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    r, turned = np.hypot(xx - cx, yy - cy), np.arctan2(yy - cy, xx - cx)
    out = material(rgb, cover, r * .8 + shift, np.abs(turned) / np.pi * 2 - 1, filaments(11, bend=.22), line=.45 * float(np.clip((thick - 3) / 6, 0, 1)),
                   deep=.55, core=.86, peak=peak, pale=pale, **look)
    if thick > 5:
        n = int(np.clip(len(xs) / S / S / 26, 4, 400))
        a, b, z, q, speed = scatter(21, n)
        reach, t = float(np.percentile(r[ys, xs], 97)), a * 2 * np.pi
        rr = ((np.abs(b) - shift / 700 * speed) % 1) * reach
        size = (1.2 + 3.4 * z) * float(np.clip(thick / 14, .5, 1.))
        out = with_grains(out, rgb, cover, np.c_[cx + rr * np.cos(t), cy + rr * np.sin(t), size, size * (1.6 + 3 * q), t, .5 + .4 * q])
    out = np.where((spark_cover > cover)[..., None], spark_rgb, out)
    return np.dstack([out, np.maximum(cover, spark_cover)]).astype(np.float32)


def blade(drawing: Image.Image, frame: np.ndarray, round_: bool, peak: float, shift: float) -> np.ndarray:
    """A drawn blade or slash: the pack's clean picture keeps its strokes, the material over it."""
    h, w = frame.shape[:2]
    q_ = np.asarray(drawing.convert('RGBA').resize((w * S, h * S), Image.LANCZOS)).astype(np.float32) / 255
    rgb, cover = q_[..., :3], q_[..., 3]
    on = cover > .5
    yy, xx = np.mgrid[0:h * S, 0:w * S].astype(np.float32)
    if round_:                                      # the circle through its outer edge, least squares
        solid = frame[..., 3] > 0
        y, x = np.nonzero(solid & ~ndimage.binary_erosion(solid))
        cx, cy = np.linalg.lstsq(np.c_[2 * x, 2 * y, np.ones(len(x))], x * x + y * y, rcond=None)[0][:2] * S
        across = np.hypot(xx - cx, yy - cy)
        along = np.arctan2(yy - cy, xx - cx) * np.median(across[on])
    else:
        points = np.stack([xx[on], yy[on]])
        c = points.mean(1)
        axis = np.linalg.eigh(np.cov(points))[1][:, 1]
        along, across = (xx - c[0]) * axis[0] + (yy - c[1]) * axis[1], -(xx - c[0]) * axis[1] + (yy - c[1]) * axis[0]
    a0, a1 = np.percentile(across[on], [1, 99])
    thick = max((a1 - a0) / 2 / S, .5)
    out = material(rgb, cover, along + shift, (across - (a0 + a1) / 2) / max((a1 - a0) / 2, 1), filaments(11, bend=.22), line=.45, deep=.55, core=.86,
                   lines_v=float(np.clip(thick / 16, .25, 1)), peak=peak)
    ys, xs = np.nonzero(on)
    rng = np.random.default_rng(int(abs(shift)) + 5)
    at = rng.integers(0, len(xs), int(np.clip(len(xs) / S / S / 15, 12, 380)))
    x, y, z, q = xs[at], ys[at], rng.random(len(at)), rng.random(len(at))
    z = np.where(z > .93, .8, z ** 3 * .4)
    turned = np.arctan2(y - cy, x - cx) + np.pi / 2 if round_ else np.full(len(at), np.arctan2(axis[1], axis[0]))
    size = (1.4 + 3.8 * z) * float(np.clip(thick / 12, .6, 1.1))
    return np.dstack([with_grains(out, rgb, cover, np.c_[x, y, size, size * (2 + 4 * q), turned, .6 + .4 * q]), cover]).astype(np.float32)


# The painted beam as a light source.

# How far the core burns past white, how much light it spills, the exposure.
GAIN = {'beam': (1.5, .62, 1.5), 'cone': (.25, .22, 1.75), 'blade': (.8, .42, 1.6), 'glow': (.9, .5, 1.5), 'ball': (.9, .5, 1.5)}


def cut_sides(on: np.ndarray, kind: str) -> dict[str, bool]:
    """The sides where the picture ends but the beam goes on: no soft edge and no glow there."""
    if kind in ('cone', 'glow'):
        limit = .25 if kind == 'cone' else .12
        return {'left': on[:, 1].mean() > limit, 'right': on[:, -2].mean() > limit, 'top': on[1].mean() > limit, 'bottom': on[-2].mean() > limit}
    if kind in ('blade', 'ball'):
        return dict.fromkeys(('left', 'right', 'top', 'bottom'), False)
    q = on.shape[1] // 10 or 1
    return {'left': on[:, 1].sum() > max(.6 * on[:, q].sum(), 3 * S), 'right': on[:, -2].sum() > max(.75 * on[:, -q].sum(), 3 * S),
            'top': False, 'bottom': False}


def lit(picture: np.ndarray, kind: str = 'beam', pale: float = PLAIN) -> np.ndarray:
    """The painted frame lit from its own core, with MARGIN round it for the glow. Straight
    alpha, 0..1."""
    m = MARGIN * S
    cut = cut_sides(picture[..., 3] > .5, kind)

    def pad(a: np.ndarray) -> np.ndarray:
        rest = [(0, 0)] * (a.ndim - 2)
        for side, width in (('top', ((m, 0), (0, 0))), ('bottom', ((0, m), (0, 0))), ('left', ((0, 0), (m, 0))), ('right', ((0, 0), (0, m)))):
            a = np.pad(a, (*width, *rest), mode='edge' if cut[side] else 'constant')
        return a
    colour, cover = pad(picture[..., :3]), pad(picture[..., 3])
    solid = cover > .5
    if not solid.any():
        return np.dstack([colour, cover]).astype(np.float32)
    hot, spill, exposure = GAIN[kind]
    depth = ndimage.distance_transform_edt(solid)
    thick = max(np.percentile(depth[solid], 95), 1.)                # half thickness, HD pixels
    level = luminance(colour)
    level = np.clip(level / max(np.percentile(level[solid], 97), .05), 0, 1.1)
    level = heat(level, pale)
    high = colour.max(-1, keepdims=True)
    own = np.percentile(np.clip(colour / np.maximum(high, 1e-3), 0, 1)[solid], 35, axis=0)      # the beam's own hue
    # a dark drawn rim becomes the beam's own colour, only dimmer
    rim = np.clip(1 - depth / (thick * .5), 0, 1)[..., None] * np.clip(1.15 - high / max(np.percentile(high[solid], 60), .05), 0, 1) * .85
    linear = colour ** 2.2 * (1 - rim) + (own ** 1.25 * .62) ** 2.2 * rim
    source = linear * (1 + hot * np.clip(level, 0, 1) ** 5)[..., None] * cover[..., None]
    spilled = sum(gain * np.stack([wide_blur(source[..., c], max(s * thick, .8)) for c in range(3)], -1)
                  for s, gain in ((.07, .30), (.20, .34), (.45, .30))) * np.clip(own ** 1.6 * .85 + .15, 0, 1)
    light = (source + spilled * spill) * exposure
    out = 1 - np.exp(-light)
    # each channel saturating by itself turns gold to lemon: a pale hue is kept outside its core
    top = np.maximum(light.max(-1, keepdims=True), 1e-4)
    keep = np.clip((pale - PLAIN) / .3, 0, 1) * np.clip(1.2 - level * 1.2, 0, 1)[..., None]
    out = np.clip(out + (light / top * (1 - np.exp(-top)) - out) * keep, 0, 1) ** (1 / 2.2)
    # the edge falls off over a part of the light's own thickness there; thin lines and loose sparks keep a full one
    own_thick = ndimage.maximum_filter(depth[::2, ::2], int(min(thick, 8 * S)) | 1).astype(np.float32)
    own_thick = np.asarray(Image.fromarray(own_thick).resize(depth.shape[::-1]))
    fall = np.clip(depth / np.clip(np.minimum(own_thick * .42, 9 * S), 1.2, None), 0, 1)
    fall = fall * fall * (3 - 2 * fall)
    alpha = cover * (1 - np.clip((own_thick / S - 1.6) / 3.5, 0, 1) * (1 - (.42 + .58 * fall)))
    alpha = np.maximum(alpha, cover * np.clip((level - .75) * 4, 0, 1) * np.clip(depth / (S * 1.5), 0, 1))
    # the glow, gone before the margin ends and never past a side the beam goes on beyond
    reach = min(thick * .5, 5.5 * S)
    shine = cover * np.clip(level * 1.2, 0, 1)
    glow = np.clip(wide_blur(shine, max(reach * .55, 1.5)) * .62 + wide_blur(shine, max(reach * 1.5, 3)) * .5, 0, .62)
    glow = glow * np.clip(thick / S / 4, .35, 1)
    yy, xx = np.mgrid[0:glow.shape[0], 0:glow.shape[1]]
    for side, x in (('left', xx), ('right', glow.shape[1] - 1 - xx), ('top', yy), ('bottom', glow.shape[0] - 1 - yy)):
        if cut[side]:
            alpha, glow = alpha * (x >= m), glow * (x >= m)
        else:
            glow = glow * np.clip(x / (m * .55), 0, 1)
    tone = np.clip(own ** .8 * .92 + .08, 0, 1)
    total = alpha + glow * (1 - alpha)
    mixed = (out * alpha[..., None] + tone * (glow * (1 - alpha))[..., None]) / np.maximum(total, 1e-4)[..., None]
    return np.dstack([np.where(total[..., None] > 1e-4, mixed, tone), total]).astype(np.float32)   # the glow's colour where nothing is: no dark fringe


def to_image(a: np.ndarray) -> Image.Image:
    return Image.fromarray((np.clip(a, 0, 1) * 255 + .5).astype(np.uint8), 'RGBA')


# The pack.

def shots() -> list[tuple[int, int, int, tuple[int, ...]]]:
    """(scene, atlas, palette, first scenes) of everything CHAINS covers."""
    palettes: dict[tuple[int, int], set[int]] = {}
    for scene, atlas, palette in read_triplets(rom()[0], 'battle_scenes'):
        palettes.setdefault((scene, atlas), set()).add(palette)
    out: dict[tuple[int, int, int], list[int]] = {}
    for (first, atlas), later in CHAINS.items():
        for palette in palettes[first, atlas]:
            for scene in (first, *later):
                if scene not in KEPT:
                    out.setdefault((scene, atlas, palette), []).append(first)
    return [(*shot, tuple(firsts)) for shot, firsts in sorted(out.items())]


def flow(slots: np.ndarray, first: int, count: int, steps: list, apex: tuple[float, float] | None) -> int:
    """Which way a palette animation runs the colours: +1 away from the cone's tip (to the right
    in a strip), -1 toward it."""
    inside = (slots >= first) & (slots < first + count)
    yy, xx = np.mgrid[0:slots.shape[0], 0:slots.shape[1]]
    place = np.hypot(xx - apex[0], yy - apex[1]) if apex else xx
    votes = 0
    for ax in (0, 1):
        a, b = np.moveaxis(slots, ax, 0)[:-1], np.moveaxis(slots, ax, 0)[1:]
        pa, pb = np.moveaxis(place, ax, 0)[:-1], np.moveaxis(place, ax, 0)[1:]
        ok = np.moveaxis(inside, ax, 0)[:-1] & np.moveaxis(inside, ax, 0)[1:] & (a != b)
        d = (b[ok] - a[ok] + count // 2) % count - count // 2
        votes += int((np.sign(d) * np.sign(pb[ok] - pa[ok])).sum())
    now, then = steps[(len(steps) - 1) // 2][0], steps[(len(steps) - 1) // 2 + 1][0]
    runs = sum((then[k] == now[k + 1]) - (then[k + 1] == now[k]) for k in range(first, first + count - 1))
    return -int(np.sign(votes) * np.sign(runs)) or 1


def drawing(shot: tuple, f: int) -> Image.Image:
    """The clean picture of a blade's frame."""
    folder, rows = clean_blades()
    return Image.open(folder / rows[(*shot[:3], f)]['file'])


@functools.lru_cache(1)
def clean_blades() -> tuple[Path, dict]:
    folder = ROOT / BLADE_SOURCE
    return folder, {frame_key(r): r for r in json.loads((folder / 'battle-sprites.json').read_text())['images'] if r.get('method') != 'light'}


def paint(shot: tuple) -> list[tuple[int, np.ndarray, np.ndarray, list]]:
    """Each frame of a scene: its number, the original's picture, the new one, and one for each
    step of its palette animation with that step's colours."""
    scene, atlas, palette, _ = shot
    frames = {f: a for f, a in scene_frames(scene, atlas, palette).items() if (a[..., 3] > 0).any()}
    if not frames:
        return []
    peak, pale = tone_peak(frames.values()), hue_level(frames.values())
    kind = 'cone' if scene in CONES else 'glow' if scene in GLOWS else 'blade' if scene in BLADES else 'beam'
    if kind == 'glow':                                          # as bright where it is fired as where it hits
        peak, pale = shot_tone(atlas, palette)
    look = {'veil': .5, 'glow': (1, .8, .86)} if atlas == 3144 else {}
    if atlas in (3241, 3240):
        look = {'white': .2}                                    # the rainbow keeps its hues
        pale = PLAIN
    if atlas == 4828:
        look = {'white': .25}                                   # its core is a pale green
    if atlas == 3164 and kind == 'cone':
        look = {'pale': pale, 'veil': .45, 'glow': (1, .93, .5), 'white': 0}

    def one(f: int, frame: np.ndarray, turn: float | None = None, inner=None) -> np.ndarray:
        if kind == 'cone':
            return lit(cone(frame, CONES[scene], inner, peak, turn if turn is not None else f / 2, straight=scene not in RAGGED, **look), kind, look.get('pale', PLAIN))
        if kind == 'blade':
            return lit(blade(drawing(shot, f), frame, scene in ROUND, peak, FLOW * f), kind)
        if kind == 'glow':
            return lit(glow_body(frame, FLOW * f, peak, pale, **look), 'ball' if scene in BALLS else kind, pale)
        return lit(beam(frame, FLOW * f, peak, pale, .45 if scene in CRISP else None, turn, **look), kind, pale)
    out = {}
    cycles = [cycle(r, palette) for r in CYCLES.get(scene, ())]
    moving = [c[:2] for c in cycles] or [cycle(STILL[scene], palette)[:2]] if cycles or scene in STILL else []
    slots = slot_maps(scene, atlas, palette) if moving else {}

    def run(f: int, first: int, count: int) -> np.ndarray:
        """The pixels that show the slots an animation runs."""
        return (slots[f] >= first) & (slots[f] < first + count) & ((slots[f] > 0) | (frames[f][..., 3] > 0))
    if cycles:
        every = [scene_frames(scene, atlas, palette, made) for _, _, steps in cycles for _, made in steps]
        peak = tone_peak([a for e in every for f, a in e.items() if f in frames])
        for f in frames:
            made, seen = [], set()
            for resource, (first, count, steps) in zip(CYCLES[scene], cycles):
                if not run(f, first, count).any():
                    continue                                    # its colours never change
                way = flow(slots[f], first, count, steps, CONES.get(scene))
                for k, (colours, data) in enumerate(steps):
                    if tuple(colours.items()) in seen:
                        continue
                    seen.add(tuple(colours.items()))
                    frame = scene_frames(scene, atlas, palette, data)[f]
                    if not (frame[..., 3] > 0).any():
                        continue
                    inner = (slots[f] >= first) & (slots[f] < first + count) & (frame[..., 3] > 0)
                    made.append((colours, resource, one(f, frame, way * k / len(steps) % 1, inner)))
            out[f] = made
    result = []
    for f, frame in frames.items():
        steps = out.get(f, [])
        result.append((f, frame, steps[len(steps) // 2][2] if steps and palette in GREEN else one(f, frame, None, run(f, *moving[0]) if moving and kind == 'cone' else None), steps))
    return result


@functools.lru_cache(None)
def shot_tone(atlas: int, palette: int) -> tuple[float, float]:
    frames = [a for s in shots() if s[0] in GLOWS and s[1:3] == (atlas, palette) for a in scene_frames(*s[:3]).values() if (a[..., 3] > 0).any()]
    return tone_peak(frames), hue_level(frames)


def solid_alpha(shot: tuple) -> float:
    """The alpha its scripts give the shot at rest: there it is drawn solid (the row's `solid`)."""
    return script_alpha().get((shot[3][0], *shot[1:3]), 255) / 255


@functools.lru_cache(1)
def script_alpha() -> dict[tuple[int, int, int], int]:
    from srw64_native.battle_graphics import read_animation_bank
    registry, out = read_triplets(rom()[0], 'battle_scenes'), {}
    for _, script in read_animation_bank(rom()[0], 'weapon'):
        for actor in script.actors:
            if actor.registry < len(registry) and actor.h5 > 100:
                key = registry[actor.registry]
                out[key] = min(out.get(key, 255), actor.h5)
    return out


def pack_shot(job: tuple[tuple, str]) -> list[dict]:
    shot, folder = job
    scene, atlas, palette, firsts = shot
    rows = []

    painted = paint(shot)
    moving = len(painted) > 2

    def save(picture: np.ndarray, name: str, size: float = 1) -> tuple[dict, Image.Image]:
        path = Path(folder) / name
        path.unlink(missing_ok=True)                    # a hard link: never write through to the bound pack
        image = to_image(picture)
        if size != 1:
            to = max(1, round(image.width * size)), max(1, round(image.height * size))
            image = Image.merge('RGBA', (*image.convert('RGB').resize(to, Image.BOX).split(), image.getchannel('A').resize(to, Image.BOX)))
        image.save(path)
        return {'file': name, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}, image
    for f, _, picture, steps in painted:
        name = f'{scene}-{atlas}-{palette}-f{f}'
        made, image = save(picture, name + '.png')
        row = {'scene': scene, 'atlas': atlas, 'palette': palette, 'frame': f, **made, 'width': image.width, 'height': image.height,
               'method': 'light', 'unit': f'beam {scene}', 'margin': MARGIN, 'solid': round(solid_alpha(shot), 3), 'ahead': list(firsts)}
        if steps:
            row['steps'] = []
            for k, (colours, resource, picture) in enumerate(steps):
                # A strip's frames are on for a tick or two each: half the size, a quarter of the memory.
                made = save(picture, f'{name}-s{k}.png', .5 if moving else 1)[0]
                own = {'ahead': [STARTED[resource]]} if len(CYCLES[scene]) > 1 else {}
                row['steps'].append({**made, 'colors': {str(slot): c for slot, c in colours.items()}, **own})
        rows.append(row)
    return rows


def sheet(out: Path, wanted: list) -> None:
    """The original beside the new picture on a middle tone, every frame of the first palettes."""
    tiles = []
    for shot in wanted:
        for f, frame, picture, steps in paint(shot):
            old = np.pad(frame, ((MARGIN, MARGIN), (MARGIN, MARGIN), (0, 0)))
            tiles.append([to_image(old).resize((old.shape[1] * 2, old.shape[0] * 2), Image.NEAREST),
                          to_image(picture).resize((old.shape[1] * 2, old.shape[0] * 2), Image.LANCZOS)])
    canvas = Image.new('RGB', (sum(max(t[k].width for t in tiles) for k in (0, 1)) + 8, sum(t[0].height + 4 for t in tiles)), (70, 84, 110))
    y, left = 0, max(t[0].width for t in tiles) + 8
    for old, new in tiles:
        canvas.paste(old, (0, y), old)
        canvas.paste(new, (left, y), new)
        y += old.height + 4
    canvas.save(out)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--into', type=Path)
    ap.add_argument('--bind', action='store_true')
    ap.add_argument('--only', type=int, nargs='+', help='first scenes of CHAINS')
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--sheet', type=Path)
    args = ap.parse_args()
    wanted = [s for s in shots() if not args.only or set(s[3]) & set(args.only)]
    if args.sheet:
        first = {}
        return sheet(args.sheet, [s for s in wanted if first.setdefault((s[0], s[1]), s[2]) == s[2]])
    if not args.into:
        ap.error('--into or --sheet is required')
    into = args.into.absolute()
    current = ROOT / json.loads(MANIFEST.read_text())['battle_sprites']['path']
    into.mkdir(parents=True, exist_ok=False)
    for path in current.iterdir():
        if path.is_file() and path.name != 'battle-sprites.json':
            os.link(path, into / path.name)
    index = json.loads((current / 'battle-sprites.json').read_text())
    with multiprocessing.Pool(args.jobs) as pool:
        added = [r for rows in pool.imap_unordered(pack_shot, [(s, str(into)) for s in wanted]) for r in rows]
    added.sort(key=frame_key)
    keys = {frame_key(r) for r in added}
    index['images'] = [r for r in index['images'] if frame_key(r) not in keys] + added
    share_files(into, index)
    print(len(added), 'beam frames,', len(wanted), 'scenes in their palettes ->', into.name)
    if args.bind:
        bind_pack(into)


if __name__ == '__main__':
    main()
