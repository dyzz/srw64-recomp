#!/usr/bin/env python3
"""Build SRW64SansJP.ttf, the Japanese text face in content/fonts, from Noto Sans JP.

HarmonyOS Sans SC, which the other languages use, draws kanji the way mainland China writes
them and has no Japanese forms to switch to (直 今 海 真 ...). Noto Sans JP (Adobe, SIL OFL 1.1,
Reserved Font Name 'Source'; github.com/google/fonts ofl/notosansjp/NotoSansJP[wght].ttf) has
them. The official file is changed so that it takes HarmonyOS Sans's place without moving
the text (docs/design/dialogue-typesetting.md):

- subset to JIS X 0208, ASCII, Latin-1 and the characters the two fonts share of the
  typographic punctuation; anything else falls back to HarmonyOS Sans SC;
- the weight axis is cut to 400-700 with Regular as the default (the source's is Thin);
- kerning is kept between Latin characters only: Noto also kerns pairs of kana, which sets
  running text unevenly and breaks its lines elsewhere (HarmonyOS Sans keeps kana an em wide);
- the line metrics are HarmonyOS Sans's.

Needs fontTools; the built font is tracked, so this runs only when the recipe changes.

    python tools/content/build_japanese_font.py --noto 'NotoSansJP[wght].ttf'
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
from types import SimpleNamespace

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

FONTS = Path(__file__).resolve().parents[2] / "content/fonts"
OUTPUT = FONTS / "SRW64SansJP.ttf"
SOURCE_SHA256 = "c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f"
NAME, POSTSCRIPT = "SRW64 Sans JP", "SRW64SansJP"


def characters() -> set[int]:
    """JIS X 0208 (the 6,879 characters of EUC-JP's two-byte part), ASCII, Latin-1 and punctuation."""
    codes = set(range(0x20, 0x7F)) | set(range(0xA0, 0x100)) - {0xAD}
    codes |= set(map(ord, "–—‘’“”„…‹›•−～〜♪"))
    for lead in range(0xA1, 0xFF):
        for trail in range(0xA1, 0xFF):
            try:
                codes.add(ord(bytes((lead, trail)).decode("euc_jp")))
            except UnicodeDecodeError:
                pass
    return codes


def latin_kerning(font: TTFont) -> None:
    """Drop the kerning pairs that take in a full-width character (kana, punctuation)."""
    narrow = SimpleNamespace(glyphs={name for name, (advance, _) in font["hmtx"].metrics.items() if advance < 1000},
                             options=subset.Options())
    table = font["GPOS"].table
    lookups = {i for record in table.FeatureList.FeatureRecord if record.FeatureTag == "kern"
               for i in record.Feature.LookupListIndex}
    for index in lookups:
        lookup = table.LookupList.Lookup[index]
        lookup.SubTable = [st for st in lookup.SubTable if getattr(st, "ExtSubTable", st).subset_glyphs(narrow)]
        lookup.SubTableCount = len(lookup.SubTable)


def rename(font: TTFont, source: str) -> None:
    name = font["name"]
    for record in list(name.names):
        if record.nameID in (1, 2, 3, 4, 6, 16, 17, 18, 21, 22, 25):
            name.removeNames(nameID=record.nameID)
    for number, value in ((1, NAME), (2, "Regular"), (3, f"{POSTSCRIPT}-Regular; modified from {source}"),
                          (4, NAME + " Regular"), (6, POSTSCRIPT + "-Regular"), (25, POSTSCRIPT)):
        name.setName(value, number, 3, 1, 0x409)


def build(source: Path, output: Path) -> None:
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise SystemExit(f"{source} is not the Noto Sans JP this recipe was written for (SHA-256 mismatch)")
    options = subset.Options()
    options.name_IDs = ["*"]
    options.layout_features = ["ccmp", "kern", "liga", "locl", "mark"]
    options.drop_tables += ["vhea", "vmtx"]     # horizontal text only
    options.hinting = False                     # text is drawn unhinted (portable_text.cpp)
    font = subset.load_font(str(source), options)
    version = font["name"].getDebugName(5).split(";")[0]
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=characters())
    subsetter.subset(font)
    font = instancer.instantiateVariableFont(font, {"wght": (400, 400, 700)})
    reference = TTFont(FONTS / "HarmonyOS_Sans_SC.ttf", lazy=True)
    latin_kerning(font)
    for field in ("ascent", "descent", "lineGap"):
        setattr(font["hhea"], field, getattr(reference["hhea"], field))
    for field in ("sTypoAscender", "sTypoDescender", "sTypoLineGap", "usWinAscent", "usWinDescent"):
        setattr(font["OS/2"], field, getattr(reference["OS/2"], field))
    rename(font, f"Noto Sans JP {version}")
    font["head"].modified = font["head"].created   # the same input gives the same bytes
    font.recalcTimestamp = False
    font.save(output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--noto", type=Path, required=True, help="NotoSansJP[wght].ttf from github.com/google/fonts (ofl/notosansjp)")
    parser.add_argument("--output", type=Path, default=OUTPUT)
    args = parser.parse_args()
    build(args.noto, args.output)
    print(f"{args.output.name}: {len(TTFont(args.output).getBestCmap())} characters, {args.output.stat().st_size:,} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
