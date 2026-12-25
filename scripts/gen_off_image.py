"""Convertit une photo en image d'extinction (540x960, 16 gris, format LVGL INDEXED_4BIT).

uv run --with pillow python scripts/gen_off_image.py photo.jpg data/off_1.bin [centre] [gamma]
`centre` : position horizontale du sujet, de 0 (gauche) à 1 (droite), 0.5 par défaut.
`gamma` : plus il est grand, plus les tons clairs sont assombris (2.2 pour un visage pâle), 1 par défaut.
"""
import sys

from PIL import Image, ImageFilter, ImageOps

W, H = 540, 960

source, target = sys.argv[1:3]
centre = float(sys.argv[3]) if len(sys.argv) > 3 else 0.5
gamma = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0

im = ImageOps.exif_transpose(Image.open(source)).convert("L")
im = ImageOps.fit(im, (W, H), Image.LANCZOS, centering=(centre, 0.5))
im = ImageOps.autocontrast(im, cutoff=(1, 1))
im = im.point([round(255 * (v / 255) ** gamma) for v in range(256)])
im = im.filter(ImageFilter.UnsharpMask(1.2, 60, 2))

greys = Image.new("P", (1, 1))
greys.putpalette([v for i in range(16) for v in (i * 17,) * 3] + [255] * (240 * 3))
px = im.convert("RGB").quantize(palette=greys, dither=Image.FLOYDSTEINBERG).tobytes()
px = bytes(min(v, 15) for v in px)

palette = b"".join(bytes([i * 17] * 3 + [255]) for i in range(16))
with open(target, "wb") as f:
    f.write(palette + bytes(px[i] << 4 | px[i + 1] for i in range(0, len(px), 2)))
