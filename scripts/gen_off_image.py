"""Converts a photo to a power-off image (540x960, 16 grays, LVGL INDEXED_4BIT format).

uv run --with pillow python scripts/gen_off_image.py photo.jpg data/off_1.bin [center] [gamma]
`center`: horizontal position of the subject, from 0 (left) to 1 (right), 0.5 by default.
`gamma`: the higher it is, the more light tones are darkened (2.2 for a pale face), 1 by default.
"""
import sys

from PIL import Image, ImageFilter, ImageOps

W, H = 540, 960

source, target = sys.argv[1:3]
center = float(sys.argv[3]) if len(sys.argv) > 3 else 0.5
gamma = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0

im = ImageOps.exif_transpose(Image.open(source)).convert("L")
im = ImageOps.fit(im, (W, H), Image.LANCZOS, centering=(center, 0.5))
im = ImageOps.autocontrast(im, cutoff=(1, 1))
im = im.point([round(255 * (v / 255) ** gamma) for v in range(256)])
im = im.filter(ImageFilter.UnsharpMask(1.2, 60, 2))

grays = Image.new("P", (1, 1))
grays.putpalette([v for i in range(16) for v in (i * 17,) * 3] + [255] * (240 * 3))
px = im.convert("RGB").quantize(palette=grays, dither=Image.FLOYDSTEINBERG).tobytes()
px = bytes(min(v, 15) for v in px)

palette = b"".join(bytes([i * 17] * 3 + [255]) for i in range(16))
with open(target, "wb") as f:
    f.write(palette + bytes(px[i] << 4 | px[i + 1] for i in range(0, len(px), 2)))
