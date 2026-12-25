#!/usr/bin/env python3
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws the four default power-off images: mountains, contour lines, star trails and ridges.

uv run --with pillow --with numpy python scripts/gen_default_images.py [folder, data by default]
"""
import sys

import numpy as np
from PIL import Image, ImageDraw

from gen_off_image import HEIGHT, WIDTH, save

SCALE = 2  # drawn larger, then reduced: smooth edges
W, H = WIDTH * SCALE, HEIGHT * SCALE


def noise(rng, size, octaves, persistence=0.5):
    """Smooth noise between -1 and 1, 1D or 2D depending on `size`. `octaves`: number of cells of each layer."""
    total, weight, amplitude = np.zeros(size), 0.0, 1.0
    for cells in octaves:
        layer = rng.uniform(-1, 1, [cells + 3] * len(size))
        for axis, length in enumerate(size):
            at = np.linspace(0, cells, length, endpoint=False)
            low, t = at.astype(int), at % 1
            t = t * t * (3 - 2 * t)
            shape = [1] * len(size)
            shape[axis] = length
            t = t.reshape(shape)
            layer = np.take(layer, low, axis) * (1 - t) + np.take(layer, low + 1, axis) * t
        total += layer * amplitude
        weight += amplitude
        amplitude *= persistence
    return total / weight


def stars(draw, rng, count, bottom):
    for _ in range(count):
        x, y = rng.uniform(0, W), rng.uniform(0, bottom)
        radius = SCALE * rng.choice([0.7, 0.9, 1.2, 1.8], p=[0.45, 0.3, 0.18, 0.07])
        draw.ellipse([x - radius, y - radius, x + radius, y + radius], fill=int(rng.uniform(150, 255)))


def fir(draw, x, base, height, gray):
    for i in range(5):
        top = base - height * (1 - i * 0.17)
        half = height * (0.07 + i * 0.045)
        draw.polygon([(x, top), (x - half, top + height * 0.3), (x + half, top + height * 0.3)], fill=gray)
    draw.rectangle([x - height * 0.02, base - height * 0.1, x + height * 0.02, base], fill=gray)


def mountains():
    rng = np.random.default_rng(7)
    image = Image.fromarray(np.repeat(np.linspace(18, 95, H)[:, None], W, 1).astype(np.uint8))
    draw = ImageDraw.Draw(image)
    stars(draw, rng, 260, H * 0.45)
    x, y, radius = W * 0.7, H * 0.17, W * 0.1
    for halo in range(12, 0, -1):
        size = radius * (1 + halo * 0.09)
        draw.ellipse([x - size, y - size, x + size, y + size], fill=36 + (12 - halo) * 7)
    draw.ellipse([x - radius, y - radius, x + radius, y + radius], fill=248)
    layers = [(0.42, 0.20, 176, 4), (0.52, 0.16, 132, 5), (0.61, 0.12, 92, 6), (0.70, 0.09, 52, 7), (0.78, 0.05, 20, 8)]
    for level, relief, gray, cells in layers:
        ridge = H * level - np.abs(noise(rng, (W,), [cells, cells * 3, cells * 9, cells * 27], 0.42)) * H * relief * 2.2
        rows = np.arange(H)[:, None]
        pixels = np.asarray(image).copy()
        depth = np.clip((rows - ridge) / (H * 0.16), 0, 1)
        slope = np.where(rows > ridge, gray + depth * 34, pixels)
        image = Image.fromarray(slope.astype(np.uint8))
    draw = ImageDraw.Draw(image)
    for _ in range(46):
        base = H * rng.uniform(0.80, 0.84)
        fir(draw, rng.uniform(0, W), base + H * 0.02, H * rng.uniform(0.05, 0.11), 8)
    draw.rectangle([0, int(H * 0.83), W, H], fill=8)
    return image


def contours():
    rng = np.random.default_rng(21)
    relief = noise(rng, (H, W), [3, 7, 15], 0.38)
    y, x = np.mgrid[0:H, 0:W]
    relief += 0.75 * np.exp(-(((x - W * 0.6) / (W * 0.36)) ** 2 + ((y - H * 0.3) / (H * 0.17)) ** 2))
    gy, gx = np.gradient(relief)
    slope = np.hypot(gx, gy) + 1e-6
    step = 0.06
    gap = np.abs(relief / step - np.round(relief / step)) * step / slope  # distance to the line, in pixels
    major = np.round(relief / step).astype(int) % 5 == 0
    width = np.where(major, 2.6, 1.1) * SCALE / 2
    ink = np.clip(width + 0.7 - gap, 0, 1) * np.where(major, 215, 130)
    image = Image.fromarray((250 - ink).astype(np.uint8))

    draw = ImageDraw.Draw(image)
    top, left = np.unravel_index(np.argmax(relief), relief.shape)
    t = np.linspace(0, 1, 240)
    path_x = W * 0.14 + (left - W * 0.14) * t + W * 0.13 * np.sin(t * 8) * (1 - t)
    path_y = H * 0.70 + (top - H * 0.70) * t + H * 0.02 * np.sin(t * 13) * (1 - t)
    points = list(zip(path_x, path_y))
    draw.line(points, fill=250, width=15 * SCALE, joint="curve")
    for i in range(0, len(points) - 5, 8):
        draw.line(points[i : i + 5], fill=0, width=5 * SCALE, joint="curve")
    size = 12 * SCALE
    for (px, py), fill in ((points[0], 250), (points[-1], 0)):
        draw.ellipse([px - size - 8, py - size - 8, px + size + 8, py + size + 8], fill=250)
        draw.ellipse([px - size, py - size, px + size, py + size], fill=fill, outline=0, width=4 * SCALE)
    return image


def star_trails():
    rng = np.random.default_rng(3)
    image = Image.fromarray(np.repeat(np.linspace(6, 58, H)[:, None], W, 1).astype(np.uint8))
    draw = ImageDraw.Draw(image)
    cx, cy = W * 0.5, H * 0.34
    for _ in range(330):
        radius = H * 0.9 * rng.uniform(0.004, 1) ** 0.8
        start = rng.uniform(0, 360)
        draw.arc([cx - radius, cy - radius, cx + radius, cy + radius], start, start + rng.uniform(28, 62),
                 fill=int(rng.choice([90, 130, 175, 225, 255], p=[0.3, 0.27, 0.2, 0.13, 0.1])), width=int(rng.choice([2, 3, 4])))
    draw.ellipse([cx - 6, cy - 6, cx + 6, cy + 6], fill=255)
    hill = H * 0.74 - noise(rng, (W,), [2, 5]) * H * 0.03
    pixels = np.asarray(image).copy()
    pixels[np.arange(H)[:, None] > hill] = 0
    image = Image.fromarray(pixels)
    draw = ImageDraw.Draw(image)
    for x in np.concatenate([rng.uniform(0, W * 0.34, 13), rng.uniform(W * 0.72, W, 11)]):
        fir(draw, x, hill[int(x)] + 16, H * rng.uniform(0.07, 0.19), 0)
    return image


def ridges():
    rng = np.random.default_rng(12)
    image = Image.new("L", (W, H), 12)
    draw = ImageDraw.Draw(image)
    x = np.arange(0, W + 1, 4)
    t = x / W
    for i in range(46):
        base = H * (0.13 + i * 0.0135)
        middle = 0.5 + 0.12 * np.sin(i * 0.35)
        bump = np.exp(-(((t - middle) / 0.19) ** 2))
        wave = np.abs(noise(rng, (len(x),), [9, 21, 47], 0.55)) * bump * H * 0.12 + noise(rng, (len(x),), [60]) * 4
        line = list(zip(x, base - wave))
        draw.polygon([*line, (W, base + 60), (0, base + 60)], fill=12)
        draw.line(line, fill=min(255, 120 + i * 4), width=2 * SCALE, joint="curve")
    return image


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "data"
    for i, draw in enumerate((mountains, contours, star_trails, ridges)):
        save(draw().resize((WIDTH, HEIGHT), Image.Resampling.LANCZOS), f"{folder}/off_{i}.bin")


if __name__ == "__main__":
    main()
