#!/usr/bin/env python3
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Converts a picture to a power-off image (540x960, 16 grays, LVGL INDEXED_4BIT format).

uv run --with pillow python scripts/gen_off_image.py photo.jpg off_1.bin [center] [gamma]
`center`: horizontal position of the subject, from 0 (left) to 1 (right), 0.5 by default.
`gamma`: the higher it is, the more light tones are darkened (2.2 for a pale face), 1 by default.
"""
import sys

from PIL import Image, ImageFilter, ImageOps

WIDTH, HEIGHT = 540, 960


def save(image, target):
    """Dithers an "L" image of 540x960 to 16 grays and writes it."""
    grays = Image.new("P", (1, 1))
    grays.putpalette([v for i in range(16) for v in (i * 17,) * 3] + [255] * (240 * 3))
    pixels = image.convert("RGB").quantize(palette=grays, dither=Image.Dither.FLOYDSTEINBERG).tobytes()
    pixels = bytes(min(v, 15) for v in pixels)
    palette = b"".join(bytes([i * 17] * 3 + [255]) for i in range(16))
    with open(target, "wb") as f:
        f.write(palette + bytes(pixels[i] << 4 | pixels[i + 1] for i in range(0, len(pixels), 2)))


def main():
    source, target = sys.argv[1:3]
    center = float(sys.argv[3]) if len(sys.argv) > 3 else 0.5
    gamma = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0

    image = ImageOps.exif_transpose(Image.open(source)).convert("L")
    image = ImageOps.fit(image, (WIDTH, HEIGHT), Image.Resampling.LANCZOS, centering=(center, 0.5))
    image = ImageOps.autocontrast(image, cutoff=(1, 1))
    image = image.point([round(255 * (v / 255) ** gamma) for v in range(256)])
    save(image.filter(ImageFilter.UnsharpMask(1.2, 60, 2)), target)


if __name__ == "__main__":
    main()
