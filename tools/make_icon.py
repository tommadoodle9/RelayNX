#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the icon the .nro carries: resources/img/icon_256.jpg.

    python3 tools/make_icon.py

hbmenu takes a 256 x 256 baseline JPEG and shows a grey placeholder for
anything else. The mark is the one main_activity.cpp draws, on a ground that
runs to the edges: the menu cuts its own corners. Needs Pillow.
"""

import math
import os

from PIL import Image, ImageDraw, ImageFilter

SIDE = 256
BIG = SIDE * 4
TEAL = (48, 214, 176)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "resources", "img", "icon_256.jpg")


def stroke(draw, points, width):
    """A thick line with mitred joins, as polygons are cleaner than lines."""
    draw.line(points, fill=255, width=width, joint="curve")


def main():
    # Night at the foot, a teal light behind the mark
    ground = Image.new("RGB", (BIG, BIG))
    draw = ImageDraw.Draw(ground)
    for y in range(BIG):
        t = y / BIG
        draw.line([(0, y), (BIG, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip((22, 52, 62), (9, 17, 33))))
    light = Image.new("L", (BIG, BIG), 0)
    ImageDraw.Draw(light).ellipse((BIG * 0.18, BIG * 0.14, BIG * 0.82, BIG * 0.78), fill=90)
    light = light.filter(ImageFilter.GaussianBlur(BIG // 8))
    ground.paste(Image.new("RGB", (BIG, BIG), (30, 120, 108)), (0, 0), light)

    mark = Image.new("L", (BIG, BIG), 0)
    pen = ImageDraw.Draw(mark)
    side = BIG * 0.70
    c = BIG / 2
    width = int(side * 0.11)
    r = side * 0.40 + width / 2
    pen.arc((c - r, c - r, c + r, c + r), math.degrees(math.pi * 0.18), math.degrees(math.pi * 1.70), fill=255, width=width)
    for lift in (-0.12, 0.21):
        peak = c + side * lift - side * 0.10
        stroke(pen, [(c - side * 0.21, peak + side * 0.19), (c, peak), (c + side * 0.21, peak + side * 0.19)], width)

    shadow = mark.filter(ImageFilter.GaussianBlur(BIG // 50)).point(lambda v: v * 0.45)
    ground.paste(Image.new("RGB", (BIG, BIG), (0, 0, 0)), (0, BIG // 70), shadow)
    ground.paste(Image.new("RGB", (BIG, BIG), TEAL), (0, 0), mark)
    ground.resize((SIDE, SIDE), Image.LANCZOS).save(OUT, "JPEG", quality=95, subsampling=0, progressive=False)
    print(OUT, os.path.getsize(OUT), "bytes")


if __name__ == "__main__":
    main()
