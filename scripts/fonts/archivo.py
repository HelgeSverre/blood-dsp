# /// script
# requires-python = ">=3.11"
# dependencies = ["fonttools>=4.50"]
# ///
"""Makes assets/fonts/archivo-{semibold,bold,expanded-heavy,expanded-black}.ttf from the variable font.

    curl -o Archivo.ttf 'https://raw.githubusercontent.com/google/fonts/main/ofl/archivo/Archivo%5Bwdth,wght%5D.ttf'
    uv run --script scripts/fonts/archivo.py Archivo.ttf assets/fonts

Same treatment as instrument_sans.py: tabular digits where the font has them, no kerning or
ligatures, a small subset, and the advance tables (1/1000 em) for `Canvas2D.set_font_advances`.
Archivo's licence names no Reserved Font Name, so the instances keep the family name.
"""

import sys
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.ttLib.scaleUpem import scale_upem
from fontTools.varLib import instancer
from instrument_sans import ASCII, OTHER, tabular_digits, width

STYLES = {
    "semibold": ("SemiBold", 600, 100),
    "bold": ("Bold", 700, 100),
    "expanded-heavy": ("Expanded Heavy", 800, 108),
    "expanded-black": ("Expanded Black", 900, 120),
}


def rename(font: TTFont, style: str) -> None:
    names = font["name"]
    for name_id in (16, 17, 21, 22, 25):
        names.removeNames(nameID=name_id)
    compact = f"Archivo-{style.replace(' ', '')}"
    for name_id, value in {
        1: f"Archivo {style}",
        2: "Regular",
        3: compact,
        4: f"Archivo {style}",
        6: compact,
    }.items():
        names.setName(value, name_id, 3, 1, 0x409)


def main(source: str, out_dir: str) -> None:
    for key, (style, weight, stretch) in STYLES.items():
        font = instancer.instantiateVariableFont(
            TTFont(source), {"wght": weight, "wdth": stretch}
        )
        tabular_digits(font)
        options = subset.Options(
            layout_features=[],
            name_IDs=["*"],
            notdef_outline=True,
            hinting=False,
            glyph_names=False,
        )
        options.drop_tables += ["GSUB", "GPOS", "GDEF", "STAT"]
        subsetter = subset.Subsetter(options)
        subsetter.populate(unicodes=ASCII + OTHER)
        subsetter.subset(font)
        if font["head"].unitsPerEm != 1000:
            scale_upem(font, 1000)
        rename(font, style)
        font["OS/2"].usWeightClass = weight
        font["OS/2"].fsSelection = (font["OS/2"].fsSelection & ~0x21) | 0x40
        font["head"].macStyle = 0
        font["head"].modified = font["head"].created
        font.recalcTimestamp = False
        path = Path(out_dir) / f"archivo-{key}.ttf"
        font.save(path)
        print(f"{path} {path.stat().st_size} bytes")
        print("  ascii:", ", ".join(str(width(font, code)) for code in ASCII))
        print(
            "  other:",
            ", ".join(f"(0x{code:X}, {width(font, code)})" for code in OTHER),
        )


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
