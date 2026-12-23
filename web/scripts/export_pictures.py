#!/usr/bin/env python3
"""Smaller AVIF copies of the site's pictures, at the sizes the pages show them.

    .venv/bin/python web/scripts/export_pictures.py

The originals in web/public stay as they are: the page falls back to them where a browser
has no AVIF, and a click on a screenshot opens them. The copies go to web/public/gen/pic
(git-ignored) as <path with - for />.<hash of the original>.<width>.avif, so a changed
original gets new names and copies without one are removed. src/lib/picture.ts puts them
in the pages. After export_images.py: the Library's units are among the originals.
"""
from __future__ import annotations

import hashlib
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

from PIL import Image

PUBLIC = Path(__file__).resolve().parents[1] / "public"
OUT = PUBLIC / "gen/pic"
# (originals, widths besides their own, quality, also at their own width)
SETS = (
    ("media/*.webp", (640, 1280), 60, True),
    ("media/scramble-gather/art/*.webp", (320, 480), 60, True),
    ("media/scramble-gather/article/*.webp", (480,), 60, True),
    ("media/scramble-gather/frames/*.webp", (480,), 65, True),
    ("brand/title-??.webp", (700,), 65, True),
    ("brand/m64-icon.png", (160, 320), 70, False),
    ("gen/units/*.webp", (160,), 65, True),
)


def make(job: tuple[Path, int, int, Path]) -> None:
    source, width, quality, target = job
    with Image.open(source) as image:
        image = image.convert("RGBA" if image.has_transparency_data else "RGB")
        if width != image.width:
            image = image.resize((width, round(image.height * width / image.width)), Image.LANCZOS)
        part = target.with_suffix(".part")          # a stopped run leaves no half picture behind
        image.save(part, "AVIF", quality=quality, speed=6, max_threads=1)
        part.replace(target)


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    jobs, keep = [], set()
    for pattern, widths, quality, own in SETS:
        for source in sorted(PUBLIC.glob(pattern)):
            with Image.open(source) as image:
                full = image.width
            digest = hashlib.sha256(source.read_bytes()).hexdigest()[:8]
            stem = str(source.relative_to(PUBLIC)).replace("/", "-")
            for width in sorted({w for w in widths if w < full} | ({full} if own else set())):
                target = OUT / f"{stem}.{digest}.{width}.avif"
                keep.add(target.name)
                if not target.exists():
                    jobs.append((source, width, quality, target))
    with ProcessPoolExecutor(max_workers=6) as pool:
        list(pool.map(make, jobs, chunksize=4))
    for old in OUT.iterdir():
        if old.name not in keep:
            old.unlink()
    print(f"gen/pic: {len(jobs)} made, {len(keep)} in all, {sum(f.stat().st_size for f in OUT.iterdir()) / 1048576:.1f} MB")


if __name__ == "__main__":
    main()
