# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the map and the routes of sim/test_hike.cpp in sim/sd/maps and sim/sd/routes. Called by make_books.py."""
import math
import os
import shutil

import make_maps

WEST, SOUTH, EAST, NORTH = 6.79, 45.88, 6.95, 45.99
PLACES = [("hut", "Refuge du Lac Blanc", 45.9815, 6.8925, 2352, "Guarded in season, 40 places, tel. +33 4 00 00 00 00"),
          ("hut", "Refuge de l'Envers des Aiguilles", 45.9, 6.9276, 2523, "Guarded in season, 46 places, water nearby"),
          ("hut", "Refuge de Bellachat", 45.9222, 6.8296, 2152, "Hostel, 18 places"),
          ("hut", "Cabane du Berger", 45.9333, 6.8511, 1812, "Unguarded, 5 places"),
          ("shelter", "Abri des Praz", 45.94, 6.885, None, None),
          ("hut", "Bivouac de la Tour-Rouge", 45.9045, 6.9246, 2822, "Unguarded, 8 places"),
          ("hut", "Refuge du Plan", 45.9056, 6.8827, 2207, ""),
          ("water", "Fontaine du Fori", 45.9254, 6.8715, 1036, "Water point"),
          ("water", None, 45.9201, 6.8502, None, "Drinking water")]


def ground():
    """One tile of contour lines that repeats without a seam."""
    rows = []
    for y in range(256):
        row = []
        for x in range(256):
            a, b = x * math.pi / 128, y * math.pi / 128
            height = 3 * (math.sin(a) + math.sin(b + math.sin(a)) + 0.4 * math.sin(2 * a - b))
            row.append(9 if abs(height - round(height)) < 0.045 else 15 if math.cos(a - b) > 0 else 14)
        rows.append(row)
    raw = b"".join(bytes([0]) + bytes(r[i] << 4 | r[i + 1] for i in range(0, 256, 2)) for r in rows)
    header = make_maps.struct.pack(">IIBBBBB", 256, 256, 4, 0, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + make_maps.chunk(b"IHDR", header)
            + make_maps.chunk(b"IDAT", make_maps.zlib.compress(raw, 9)) + make_maps.chunk(b"IEND", b""))


def tile(latitude, longitude, zoom):
    s = math.sin(math.radians(latitude))
    return (int((longitude + 180) / 360 * 2 ** zoom),
            int((0.5 - math.log((1 + s) / (1 - s)) / (4 * math.pi)) * 2 ** zoom))


def build_map(path):
    if os.path.exists(path):
        os.remove(path)
    db = make_maps.sqlite3.connect(path)
    db.executescript(make_maps.METADATA + make_maps.TILES + make_maps.INDEX
                     + "CREATE TABLE places (kind TEXT, name TEXT, lat REAL, lon REAL, ele INTEGER, note TEXT);")
    db.executemany("INSERT INTO metadata VALUES (?, ?)", [
        ("name", "Valley"), ("bounds", f"{WEST},{SOUTH},{EAST},{NORTH}"),
        ("attribution", "© IGN, © OpenStreetMap contributors, Huts: refuges.info (CC BY-SA 2.0)")])
    picture = ground()
    for zoom in range(13, 17):
        (left, top), (right, bottom) = tile(NORTH, WEST, zoom), tile(SOUTH, EAST, zoom)
        db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)",
                       [(zoom, x, 2 ** zoom - 1 - y, picture) for x in range(left, right + 1) for y in range(top, bottom + 1)])
    db.executemany("INSERT INTO places VALUES (?, ?, ?, ?, ?, ?)", PLACES)
    make_maps.finish(db)


def build_route(path, name, points):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'<?xml version="1.0" encoding="UTF-8"?>\n<gpx version="1.1"><trk><name>{name}</name><trkseg>\n')
        f.writelines(f'<trkpt lat="{lat:.6f}" lon="{lon:.6f}"><ele>{ele:.0f}</ele></trkpt>\n' for lat, lon, ele in points)
        f.write("</trkseg></trk></gpx>\n")


def loop(count=900):
    for i in range(count + 1):
        a = i / count * 2 * math.pi
        r = 1400 * (1 + 0.25 * math.sin(3 * a) + 0.04 * math.sin(23 * a))
        yield 45.924 + r * math.sin(a) / 111320, 6.869 + (r * math.cos(a) - 1400) / 77400, 1300 - 250 * math.cos(a)


def main():
    for folder in ("maps", "routes"):
        shutil.rmtree(f"sim/sd/{folder}", ignore_errors=True)
        os.makedirs(f"sim/sd/{folder}")
    build_map("sim/sd/maps/valley.mbtiles")
    with open("sim/sd/maps/damaged.mbtiles", "w") as f:
        f.write("not a map\n" * 1000)
    build_route("sim/sd/routes/lake.gpx", "Tour of the lake", loop())
    build_route("sim/sd/routes/far.gpx", "Far away", [(43 + i / 1000, 0.1, 500) for i in range(100)])
    for i in range(1, 9):
        build_route(f"sim/sd/routes/tour-du-mont-blanc-{i}.gpx", f"Étape {i}", [(45.9, 6.8 + j / 1000, 1000) for j in range(9)])
    with open("sim/sd/routes/broken.gpx", "w") as f:
        f.write("not a route\n" * 100)
