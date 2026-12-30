#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws Relay NX's wide cover: resources/img/banner.png.

    python3 tools/make_banner.py

The banner is the app's mark and name on the dark ground the icon sits on,
with the accent running under the name. It is the README's crest. Needs Pillow; the font is the one the machine
has, so the result is a picture to commit, not a build step.
"""

from __future__ import annotations

import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

WIDTH, HEIGHT = 1920, 640
GROUND = (17, 21, 27)
ACCENT = (48, 214, 176)
INK = (233, 241, 244)
QUIET = (142, 156, 170)

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICON = os.path.join(HERE, "resources", "img", "relaynx_icon.jpg")
OUT = os.path.join(HERE, "resources", "img", "banner.png")

FONTS = [
    "C:/Windows/Fonts/segoeuib.ttf",
    "C:/Windows/Fonts/seguisb.ttf",
    "C:/Windows/Fonts/arialbd.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
]


def font(size: int) -> ImageFont.FreeTypeFont:
    for path in FONTS:
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    raise SystemExit("no font found: edit FONTS in tools/make_banner.py")


def ground() -> Image.Image:
    image = Image.new("RGB", (WIDTH, HEIGHT), GROUND)

    # A teal light from the mark's corner, and the ground darker at the far
    # end so the name has somewhere to sit
    glow = Image.new("RGB", (WIDTH, HEIGHT), GROUND)
    draw = ImageDraw.Draw(glow)
    for i in range(24):
        radius = 900 - i * 34
        alpha = 10 + i
        draw.ellipse(
            (60 - radius, HEIGHT // 2 - radius, 60 + radius, HEIGHT // 2 + radius),
            fill=tuple(min(255, GROUND[c] + ACCENT[c] * alpha // 255) for c in range(3)),
        )
    glow = glow.filter(ImageFilter.GaussianBlur(60))
    image = Image.blend(image, glow, 0.55)

    shade = Image.new("L", (WIDTH, HEIGHT), 0)
    shade_draw = ImageDraw.Draw(shade)
    for x in range(WIDTH):
        shade_draw.line([(x, 0), (x, HEIGHT)], fill=int(70 * x / WIDTH))
    return Image.composite(Image.new("RGB", (WIDTH, HEIGHT), (8, 10, 13)), image, shade)


def main() -> int:
    if not os.path.exists(ICON):
        print("the mark is missing: " + ICON, file=sys.stderr)
        return 1

    banner = ground()

    side = 288
    mark = Image.open(ICON).convert("RGB").resize((side, side), Image.LANCZOS)
    # The icon is a JPEG: its rounded corners are black, not clear
    shape = Image.new("L", (side * 4, side * 4), 0)
    ImageDraw.Draw(shape).rounded_rectangle((24, 24, side * 4 - 24, side * 4 - 24), radius=side, fill=255)
    banner.paste(mark, (152, (HEIGHT - side) // 2), shape.resize((side, side), Image.LANCZOS))

    draw = ImageDraw.Draw(banner)
    left = 152 + side + 84

    name = font(132)
    draw.text((left, 150), "Relay NX", font=name, fill=INK)

    # The accent under the name, clear of its descenders
    _, _, _, name_bottom = draw.textbbox((left, 150), "Relay NX", font=name)
    line_y = name_bottom + 30
    draw.rounded_rectangle((left + 4, line_y, left + 4 + 132, line_y + 8), radius=4, fill=ACCENT)

    tagline = font(46)
    draw.text((left, line_y + 42), "Homebrew and games, from your catalogues, onto the card.",
              font=tagline, fill=QUIET)

    small = font(30)
    draw.text((left, line_y + 124), "An installer and a library for the Nintendo Switch",
              font=small, fill=(116, 130, 146))

    banner.save(OUT)
    print(OUT)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
