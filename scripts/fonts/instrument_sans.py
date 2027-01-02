# /// script
# requires-python = ">=3.11"
# dependencies = ["fonttools>=4.50"]
# ///
"""Makes assets/fonts/instrument-sans-{regular,semibold,bold}.ttf from the variable font.

    curl -o InstrumentSans.ttf 'https://raw.githubusercontent.com/google/fonts/main/ofl/instrumentsans/InstrumentSans%5Bwdth,wght%5D.ttf'
    uv run --script scripts/fonts/instrument_sans.py InstrumentSans.ttf assets/fonts

The digits are the tabular ones. Kerning and ligatures are left out, so a text is as wide as the
sum of its glyphs in every backend. The last lines printed are the advance tables (1/1000 em)
for `Canvas2D.set_font_advances`.
"""

import sys
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ASCII = list(range(0x20, 0x7F))
OTHER = [0xB0, 0xB7, 0xD7, 0x2013, 0x2014, 0x2019, 0x2026, 0x2212]
WEIGHTS = {"regular": ("Regular", 400), "semibold": ("SemiBold", 600), "bold": ("Bold", 700)}


def tabular_digits(font: TTFont) -> None:
    gsub = font["GSUB"].table
    swap: dict[str, str] = {}
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag == "tnum":
            for index in record.Feature.LookupListIndex:
                for table in gsub.LookupList.Lookup[index].SubTable:
                    table = getattr(table, "ExtSubTable", table)
                    swap.update(table.mapping)
    for table in font["cmap"].tables:
        for digit in range(0x30, 0x3A):
            if digit in table.cmap:
                table.cmap[digit] = swap.get(table.cmap[digit], table.cmap[digit])


def rename(font: TTFont, style: str) -> None:
    family = "Instrument Sans" if style == "Regular" else f"Instrument Sans {style}"
    names = font["name"]
    for name_id in (16, 17, 21, 22, 25):
        names.removeNames(nameID=name_id)
    for name_id, value in {
        1: family,
        2: "Regular",
        3: f"InstrumentSans-{style}",
        4: f"Instrument Sans {style}",
        6: f"InstrumentSans-{style}",
    }.items():
        names.setName(value, name_id, 3, 1, 0x409)


def width(font: TTFont, code: int) -> int:
    return round(font["hmtx"][font.getBestCmap()[code]][0] * 1000 / font["head"].unitsPerEm)


def main(source: str, out_dir: str) -> None:
    for key, (style, weight) in WEIGHTS.items():
        font = instancer.instantiateVariableFont(TTFont(source), {"wght": weight, "wdth": 100})
        tabular_digits(font)
        options = subset.Options(layout_features=[], name_IDs=["*"], notdef_outline=True, hinting=False, glyph_names=False)
        options.drop_tables += ["GSUB", "GPOS", "GDEF", "STAT"]
        subsetter = subset.Subsetter(options)
        subsetter.populate(unicodes=ASCII + OTHER)
        subsetter.subset(font)
        rename(font, style)
        font["OS/2"].usWeightClass = weight
        font["OS/2"].fsSelection = (font["OS/2"].fsSelection & ~0x21) | 0x40
        font["head"].macStyle = 0
        font["head"].modified = font["head"].created
        font.recalcTimestamp = False
        path = Path(out_dir) / f"instrument-sans-{key}.ttf"
        font.save(path)
        print(f"{path} {path.stat().st_size} bytes")
        print("  ascii:", ", ".join(str(width(font, code)) for code in ASCII))
        print("  other:", ", ".join(f"(0x{code:X}, {width(font, code)})" for code in OTHER))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
