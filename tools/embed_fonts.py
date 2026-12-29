#!/usr/bin/env python3
"""Embed Blood DSP's bundled SIL OFL 1.1 TrueType fonts into a self-contained C header."""
from pathlib import Path
import sys

def emit_array(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in data[i:i+16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append(f"static const uint32_t {name}_len = {len(data)}u;\n")
    return "\n".join(lines)

def main() -> int:
    root = Path(__file__).resolve().parent.parent
    fonts_dir = root / "assets" / "fonts"
    out_path = Path(sys.argv[1]) if len(sys.argv) > 1 else (root / "build" / "gen" / "blood_default_fonts.h")
    out_path.parent.mkdir(parents=True, exist_ok=True)

    parts = [
        "#ifndef BLOOD_DEFAULT_FONTS_H",
        "#define BLOOD_DEFAULT_FONTS_H",
        "#include <stdint.h>",
        "/* Auto-generated from assets/fonts (SIL OFL 1.1: Inter, Audiowide, Chakra Petch, JetBrains Mono, VT323) */\n",
    ]
    mapping = [
        ("kBloodFontRegular",          "ui-regular.ttf"),
        ("kBloodFontBold",             "ui-bold.ttf"),
        ("kBloodFontWordmark",         "wordmark.ttf"),
        ("kBloodFontChakraMedium",     "chakra-medium.ttf"),
        ("kBloodFontChakraSemiBold",   "chakra-semibold.ttf"),
        ("kBloodFontChakraBold",       "chakra-bold.ttf"),
        ("kBloodFontChakraBoldItalic", "chakra-bold-italic.ttf"),
        ("kBloodFontJBMonoMedium",     "jetbrains-mono-medium.ttf"),
        ("kBloodFontJBMonoBold",       "jetbrains-mono-bold.ttf"),
        ("kBloodFontVT323",            "vt323-regular.ttf"),
    ]
    for sym, fname in mapping:
        p = fonts_dir / fname
        if not p.is_file():
            sys.stderr.write(f"ERROR: missing font file {p}\n")
            return 1
        parts.append(emit_array(sym, p.read_bytes()))
    parts.append("#endif /* BLOOD_DEFAULT_FONTS_H */\n")
    out_path.write_text("\n".join(parts))
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
