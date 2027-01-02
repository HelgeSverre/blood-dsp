# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow>=11"]
# ///
"""Take the pictures in docs/widgets/ from the widget gallery.

Usage: uv run scripts/docs/widget_shots.py <gallery standalone> <output folder>

The places of the widgets come from the SHOTS table in docs/widget-gallery/ui.blood. Every widget is
taken in Graphite (`<name>-dark.png`) and Paper (`<name>-light.png`); `looks.png` shows all four looks.
"""

import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SCALE = 2
LOOKS = ["graphite", "paper", "dark_studio", "light_lab"]
# What to do in the window before the picture is taken, in points.
POSES = {
    0: [],
    1: ["--click", "700,188"],  # text field: typing
    2: ["--click", "1180,332"],  # menu: open
    3: ["--click", "1066,770", "--hover", "934,770"],  # third knob focused, second under the pointer
    4: ["--hover", "790,858"],  # tooltip
    5: ["--key", "5"],  # second page
}
SHOT = re.compile(
    r'Shot \{ name: "(\w+)", x: ([\d.]+)f32, y: ([\d.]+)f32, w: ([\d.]+)f32, h: ([\d.]+)f32, pose: (\d+)u32 \}'
)


def snapshot(app: str, folder: Path, look: int, pose: int) -> Image.Image:
    out = folder / f"{look}-{pose}.png"
    cmd = [app, "--scale", str(SCALE), "--key", str(look + 1), *POSES[pose], "--snapshot", str(out)]
    subprocess.run(cmd, check=True, capture_output=True, timeout=60)
    return Image.open(out).convert("RGB")


def crop(window: Image.Image, place: tuple[float, ...]) -> Image.Image:
    x, y, w, h = (round(v * SCALE) for v in place)
    return window.crop((x, y, x + w, y + h))


def save(picture: Image.Image, path: Path) -> None:
    picture.quantize(256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE).save(path, optimize=True)


def main() -> None:
    app, out = sys.argv[1], Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "docs/widget-gallery/ui.blood").read_text()
    shots = {m[0]: (tuple(map(float, m[1:5])), int(m[5])) for m in SHOT.findall(source)}
    if not shots:
        sys.exit("no SHOTS table found in docs/widget-gallery/ui.blood")
    jobs = sorted({(look, pose) for look in (0, 1) for _, pose in shots.values()} | {(2, 0), (3, 0)})
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(4) as pool:
        images = pool.map(lambda job: snapshot(app, Path(tmp), *job), jobs)
        windows = dict(zip(jobs, images, strict=True))
    for name, (place, pose) in shots.items():
        save(crop(windows[0, pose], place), out / f"{name}-dark.png")
        save(crop(windows[1, pose], place), out / f"{name}-light.png")
    parts = [crop(windows[look, 0], shots["panel"][0]) for look in range(len(LOOKS))]
    w, h = parts[0].size
    sheet = Image.new("RGB", (w * 2, h * 2))
    for i, part in enumerate(parts):
        sheet.paste(part, (i % 2 * w, i // 2 * h))
    save(sheet, out / "looks.png")
    print(f"[OK] {len(shots) * 2 + 1} pictures in {out}")


if __name__ == "__main__":
    main()
