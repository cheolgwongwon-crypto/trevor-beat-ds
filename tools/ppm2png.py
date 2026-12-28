#!/usr/bin/env python3
"""Convert TREVOR BEAT DS PPM previews (256x384: top+bottom screen) to crisp
2x nearest-neighbour PNGs with a small gap drawn between the two screens."""
import glob
import os
import sys

from PIL import Image

SCREEN_W, SCREEN_H = 256, 192
SCALE = 2
GAP = 8


def convert(src, dst):
    im = Image.open(src).convert("RGB")
    w, h = im.size
    assert w == SCREEN_W and h == SCREEN_H * 2, (src, im.size)
    canvas = Image.new("RGB", (SCREEN_W * SCALE, SCREEN_H * 2 * SCALE + GAP), (24, 26, 34))
    top = im.crop((0, 0, SCREEN_W, SCREEN_H)).resize((SCREEN_W * SCALE, SCREEN_H * SCALE), Image.NEAREST)
    bot = im.crop((0, SCREEN_H, SCREEN_W, SCREEN_H * 2)).resize(
        (SCREEN_W * SCALE, SCREEN_H * SCALE), Image.NEAREST
    )
    canvas.paste(top, (0, 0))
    canvas.paste(bot, (0, SCREEN_H * SCALE + GAP))
    canvas.save(dst, optimize=True)


def main():
    args = sys.argv[1:]
    if len(args) == 2:
        convert(args[0], args[1])
        return
    folder = args[0] if args else "shots"
    for src in sorted(glob.glob(os.path.join(folder, "*.ppm"))):
        dst = os.path.splitext(src)[0] + ".png"
        convert(src, dst)
        print("png", dst)


if __name__ == "__main__":
    main()
