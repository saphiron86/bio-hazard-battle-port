"""Build the app icons from the biohazard outline, icon/biohazard.svg (yours, not in the repo).

Usage: python tools/make_icons.py     (needs: pip install pillow resvg_py)

Writes (committed, so builds need neither the SVG nor these libraries):
  port/icon/bhb.ico   Windows: 16, 24, 32, 48, 64, 128 and 256 pixels, built into bhb.exe
                      through port/icon/bhb.rc; SDL gives the window and taskbar the same icon
  port/icon/bhb.png   256 x 256, for Linux (desktop files, Steam's non-Steam game icon)
  android/app/src/main/res/   launcher icons: legacy mipmaps, and an adaptive icon (Android 8+)
                      with a monochrome layer for themed icons (as the Castle of Illusion port's)

The outline is drawn at each size (not scaled down from 256), centred on a square, and filled
with a diagonal gradient, top left to bottom right, in the title screen's colours: the logo's
magenta lettering, the gold of its centre and the teal of its wings (sampled from frame 500).
"""
import io
import re
import sys
from pathlib import Path

import resvg_py
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "icon" / "biohazard.svg"
OUT = ROOT / "port" / "icon"
RES = ROOT / "android" / "app" / "src" / "main" / "res"
BACKGROUND = "#14141E"   # the adaptive icon's background: near black, a little blue
SIZES = [16, 24, 32, 48, 64, 128, 256]
STOPS = [(0.0, (0xB6, 0x00, 0xB6)), (0.5, (0xFF, 0xB6, 0x24)), (1.0, (0x00, 0xB6, 0x91))]
MARGIN = 1 / 32     # of the square, each side


def gradient_color(t):
    for (t0, c0), (t1, c1) in zip(STOPS, STOPS[1:]):
        if t <= t1:
            f = (t - t0) / (t1 - t0)
            return tuple(round(a + (b - a) * f) for a, b in zip(c0, c1))
    return STOPS[-1][1]


def mask(svg_text, width, height, size):
    """The outline as an alpha mask, fitted and centred in a size x size square."""
    scale = size * (1 - 2 * MARGIN) / max(width, height)
    w, h = max(1, round(width * scale)), max(1, round(height * scale))
    # Drawn at w x h pixels: the root's own width and height (in pt) give way to these.
    sized = re.sub(r'<svg\b[^>]*?>', lambda m: re.sub(r'\s(width|height)="[^"]*"', "", m.group(0))
                   .replace("<svg", f'<svg width="{w}" height="{h}"', 1), svg_text, count=1)
    png = bytes(resvg_py.svg_to_bytes(svg_string=sized))
    shape = Image.open(io.BytesIO(png)).convert("RGBA").getchannel("A")
    square = Image.new("L", (size, size), 0)
    square.paste(shape, ((size - w) // 2, (size - h) // 2))
    return square


def gradient(svg_text, width, height):
    """The 256 x 256 diagonal gradient, stretched over the shape itself (its first and last
    pixels along x + y) so the magenta and the teal fall on the outline, not the empty corners."""
    n = 256
    pixels = mask(svg_text, width, height, n).load()
    sums = [x + y for y in range(n) for x in range(n) if pixels[x, y] > 128]
    lo, hi = min(sums), max(sums)
    ramp = Image.new("RGB", (n, n))
    ramp.putdata([gradient_color(min(1.0, max(0.0, (x + y - lo) / (hi - lo))))
                  for y in range(n) for x in range(n)])
    return ramp


def render(svg_text, width, height, ramp, size):
    """The outline drawn at size pixels (not reduced from 256), filled with the gradient."""
    icon = (ramp if size == ramp.width else ramp.resize((size, size), Image.LANCZOS)).convert("RGBA")
    icon.putalpha(mask(svg_text, width, height, size))
    return icon


def main():
    if not SOURCE.exists():
        sys.exit(f"{SOURCE} is missing: the icon's outline is not in the repo")
    svg_text = SOURCE.read_text(encoding="utf-8")
    # The outline's own size, from its viewBox.
    box = re.search(r'viewBox="([\d.\s-]+)"', svg_text).group(1).split()
    width, height = float(box[2]), float(box[3])
    ramp = gradient(svg_text, width, height)
    images = {size: render(svg_text, width, height, ramp, size) for size in SIZES}
    OUT.mkdir(parents=True, exist_ok=True)
    big = images[256]
    big.save(OUT / "bhb.ico", format="ICO", sizes=[(s, s) for s in SIZES],
             append_images=[images[s] for s in SIZES if s != 256])
    big.save(OUT / "bhb.png", optimize=True)
    print("wrote", OUT / "bhb.ico", "and", OUT / "bhb.png")

    # Android. Legacy launcher icons (before Android 8): the outline at most 5/6 of the icon.
    # Adaptive icons: a 108 dp foreground, of which only the middle 66 dp is sure to show.
    # The monochrome layer (themed icons): the outline in white.
    def placed(size, fill, mono=False):
        inner = round(size * fill)
        art = render(svg_text, width, height, ramp, inner)
        if mono:
            art = Image.merge("RGBA", (*Image.new("RGB", art.size, (255, 255, 255)).split(), art.getchannel("A")))
        square = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        square.paste(art, ((size - inner) // 2, (size - inner) // 2))
        return square
    for name, density in {"mdpi": 1, "hdpi": 1.5, "xhdpi": 2, "xxhdpi": 3, "xxxhdpi": 4}.items():
        folder = RES / f"mipmap-{name}"
        folder.mkdir(parents=True, exist_ok=True)
        placed(round(48 * density), 5 / 6).save(folder / "ic_launcher.png", optimize=True)
        layer = round(108 * density)
        placed(layer, 62 / 108).save(folder / "ic_launcher_foreground.png", optimize=True)
        placed(layer, 62 / 108, mono=True).save(folder / "ic_launcher_monochrome.png", optimize=True)
    (RES / "mipmap-anydpi-v26").mkdir(parents=True, exist_ok=True)
    (RES / "mipmap-anydpi-v26" / "ic_launcher.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<!-- Generated by tools/make_icons.py. -->\n'
        '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
        '    <background android:drawable="@color/ic_launcher_background" />\n'
        '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
        '    <monochrome android:drawable="@mipmap/ic_launcher_monochrome" />\n'
        '</adaptive-icon>\n', encoding="utf-8", newline="\n")
    (RES / "values").mkdir(parents=True, exist_ok=True)
    (RES / "values" / "ic_launcher_background.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<!-- Generated by tools/make_icons.py. -->\n'
        '<resources>\n'
        f'    <color name="ic_launcher_background">{BACKGROUND}</color>\n'
        '</resources>\n', encoding="utf-8", newline="\n")
    print("wrote the Android launcher icons in", RES)


if __name__ == "__main__":
    main()
