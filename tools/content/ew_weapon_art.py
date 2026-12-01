#!/usr/bin/env python3
"""The host's own battle picture for the rule ew-keep-weapons (src/host/ew_weapons.hpp): サンドロック
カスタム holding the TV machine's beam machine gun, its front arm straight (docs/gameplay/
rule-fixes.md §2.8).

    python3 tools/content/ew_weapon_art.py publish HD.png

The drawing is 8x the stance's 96x96 canvas (scene 2320's bounds, origin at (48, 91)), 768x768
or a multiple. It exists only in the art pack: `publish` puts it into the host-image pack
(assets/hd-ai/host-images/v1, ew/sandrock-custom-bmg.png) and rewrites the pack's index, whose
sha256 content/art/stage1-hd.json (host_images) then takes. In HD image mode the host draws it
over a copy of the ROM's stance (ew_weapons_sprite.hpp); in the original image mode the TV
animation plays as it is.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
PACK = ROOT / "assets/hd-ai/host-images/v1"
DRAWING = "ew/sandrock-custom-bmg.png"
SIZE = 96


def publish(source: Path) -> None:
    with Image.open(source) as image:
        if image.width != image.height or image.width % (SIZE * 8):
            raise SystemExit(f"{image.size}: square, a multiple of {SIZE * 8}")
    target = PACK / DRAWING
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    images = []
    for path in sorted(PACK.rglob("*.png")):
        with Image.open(path) as image:
            width, height = image.size
        images.append({"file": path.relative_to(PACK).as_posix(), "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                       "width": width, "height": height})
    index = PACK / "host-images.json"
    index.write_text(json.dumps({"schema": "srw64.host-images.v1", "images": images}, indent=2) + "\n")
    digest = hashlib.sha256(index.read_bytes()).hexdigest()
    print(f"{index.relative_to(ROOT)}: {len(images)} images; content/art/stage1-hd.json host_images "
          f"manifest_sha256 → {digest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["publish"])
    parser.add_argument("drawing", type=Path)
    args = parser.parse_args()
    publish(args.drawing)
