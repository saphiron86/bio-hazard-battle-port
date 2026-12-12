"""Tile a folder of captures (bhb --capture-every) into one labelled contact sheet.

Usage: python tools/sheet.py DIR OUT.png [columns] [scale]
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw


def main():
    src, out = Path(sys.argv[1]), sys.argv[2]
    cols = int(sys.argv[3]) if len(sys.argv) > 3 else 5
    scale = float(sys.argv[4]) if len(sys.argv) > 4 else 0.5
    files = sorted(src.glob("*.bmp"))
    if not files:
        raise SystemExit("no .bmp files in %s" % src)
    imgs = [Image.open(f).convert("RGB") for f in files]
    w, h = int(imgs[0].width * scale), int(imgs[0].height * scale)
    rows = (len(imgs) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * (w + 4), rows * (h + 16)), (40, 40, 40))
    draw = ImageDraw.Draw(sheet)
    for i, (f, im) in enumerate(zip(files, imgs)):
        x, y = (i % cols) * (w + 4), (i // cols) * (h + 16)
        sheet.paste(im.resize((w, h), Image.NEAREST), (x, y + 14))
        draw.text((x + 2, y + 1), f.stem.lstrip("0") or "0", fill=(255, 255, 0))
    sheet.save(out)


if __name__ == "__main__":
    main()
