#!/usr/bin/env -S uv run --script
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "contourpy==1.4.0",
#   "font-source-sans-pro==0.0.1",
#   "numpy>=2.0,<3",
#   "pillow>=11,<13",
#   "pmtiles==3.8.2",
#   "requests>=2.32,<3",
#   "resvg-py==0.6.0",
#   "scipy>=1.14,<2",
# ]
# ///
"""Makes an offline map for the e-paper device: one .mbtiles file to copy into /maps on the SD card.

uv run tools/make_map.py --around 45.9237,6.8694 --radius 8 -o chamonix.mbtiles
uv run tools/make_map.py --route tour.gpx --margin 2 --source osm -o tour.mbtiles
uv run tools/make_map.py --from other-map.gpkg -o other.mbtiles
"""

import argparse
import io
import json
import math
import multiprocessing
import os
import re
import signal
import sqlite3
import struct
import sys
import threading
import time
import xml.etree.ElementTree as ET
import zlib
from concurrent.futures import ThreadPoolExecutor
from html import escape
from pathlib import Path

import numpy as np
import requests
from PIL import Image
from scipy import ndimage

TILE = 256
WORLD_M = 40075016.686
USER_AGENT = "make_map.py/1.0 (offline hiking maps)"

IGN_URL = (
    "https://data.geopf.fr/wmts?SERVICE=WMTS&VERSION=1.0.0&REQUEST=GetTile&LAYER=GEOGRAPHICALGRIDSYSTEMS.PLANIGNV2"
    "&STYLE=normal&TILEMATRIXSET=PM&FORMAT=image/png&TILEMATRIX={z}&TILEROW={y}&TILECOL={x}"
)
ELEVATION_URL = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"
OVERPASS_URL = "https://overpass-api.de/api/interpreter"
REFUGES_URL = (
    "https://www.refuges.info/api/bbox?bbox={},{},{},{}&type_points=7,9,10,23,29&nb_points=all"
    "&detail=complet&format=geojson&format_texte=texte"
)

CREDIT_IGN = "© IGN"
CREDIT_OSM = "© OpenStreetMap contributors"
CREDIT_ELEVATION = "Elevation: Mapzen terrain tiles (Copernicus EU-DEM, SRTM, GMTED2010)"
CREDIT_REFUGES = "Huts: refuges.info (CC BY-SA 2.0)"

# Average size of a finished tile in bytes, measured near Chamonix (the heaviest case).
TILE_BYTES = {"ign": 7500, "osm": 8500, "from": 15000}


class Problem(Exception):
    """Something the user can fix: shown without a traceback."""


# ---------------------------------------------------------------------------------------------------------------------
# Area. Positions are (x, y) in Web Mercator, from 0 to 1 over the whole world, y going down.


def world(lat, lon):
    lat = np.radians(np.clip(lat, -85, 85))
    return np.stack([(np.asarray(lon) + 180) / 360, (1 - np.arcsinh(np.tan(lat)) / math.pi) / 2], -1)


def lat_lon(x, y):
    return math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y)))), x * 360 - 180


def read_gpx(path):
    """The lines of a GPX file: one array of positions for each track segment or route."""
    try:
        root = ET.parse(path).getroot()
    except (ET.ParseError, OSError) as error:
        raise Problem(f"{path}: not a readable GPX file ({error})") from None
    lines = []
    for element in root.iter():
        if element.tag.rpartition("}")[2] in ("trkseg", "rte"):
            points = [(float(p.get("lat")), float(p.get("lon"))) for p in element if p.get("lat") and p.get("lon")]
            if points:
                lines.append(world(*np.array(points).T))
    if not lines:
        raise Problem(f"{path}: no track and no route in this file")
    return lines


def tiles_near(lines, km, zoom):
    """The tiles at less than km of the lines."""
    size = 2**zoom
    found = set()
    for line in lines:
        radius = km * 1000 / (WORLD_M * math.cos(math.radians(lat_lon(*line[0])[0]))) * size
        step = max(radius / 4, 0.1)
        points = [line[0] * size]
        for target in line[1:] * size:
            length = np.hypot(*(target - points[-1]))
            if length >= step:
                start, count = points[-1], math.ceil(length / step)
                points += [start + (target - start) * i / count for i in range(1, count + 1)]
        points.append(line[-1] * size)
        for px, py in points:
            for y in range(int(py - radius), int(py + radius) + 1):
                dy = max(y - py, 0, py - y - 1)
                reach = math.sqrt(max(radius**2 - dy**2, 0))
                found.update((x, y) for x in range(int(px - reach), int(px + reach) + 1))
    return {(x, y) for x, y in found if 0 <= x < size and 0 <= y < size}


def tiles_in_box(box, zoom):
    west, south, east, north = box
    (x0, y0), (x1, y1) = (world(north, west) * 2**zoom).astype(int), (world(south, east) * 2**zoom).astype(int)
    return {(int(x), int(y)) for x in range(x0, x1 + 1) for y in range(y0, y1 + 1)}


def numbers(text, count, what):
    try:
        values = [float(v) for v in text.split(",")]
    except ValueError:
        values = []
    if len(values) != count:
        raise Problem(f"{what} expected, separated by commas and without spaces: {text}")
    return values


def area(args):
    """A function that gives the set of tiles of a zoom, or None when no area is asked."""
    if args.around:
        lat, lon = numbers(args.around, 2, "LAT,LON")
        line = [world(lat, lon)[None]]
        return lambda zoom: tiles_near(line, args.radius, zoom)
    if args.route:
        lines = read_gpx(args.route)
        return lambda zoom: tiles_near(lines, args.margin, zoom)
    if args.bbox:
        box = numbers(args.bbox, 4, "WEST,SOUTH,EAST,NORTH")
        if box[0] >= box[2] or box[1] >= box[3]:
            raise Problem("--bbox: WEST,SOUTH,EAST,NORTH expected, in this order")
        return lambda zoom: tiles_in_box(box, zoom)
    return None


def bounds(tiles, zoom):
    """west, south, east, north in degrees."""
    xs, ys = [x for x, _ in tiles], [y for _, y in tiles]
    north, west = lat_lon(min(xs) / 2**zoom, min(ys) / 2**zoom)
    south, east = lat_lon((max(xs) + 1) / 2**zoom, (max(ys) + 1) / 2**zoom)
    return west, south, east, north


# ---------------------------------------------------------------------------------------------------------------------
# Downloads. Everything received goes first in a work file next to the map: an interrupted run continues from there.


class Progress:
    def __init__(self, what, total):
        self.what, self.total, self.done, self.start, self.shown = what, total, 0, time.time(), 0

    def step(self):
        self.done += 1
        now = time.time()
        if now - self.shown < 0.3 and self.done < self.total:
            return
        self.shown = now
        left = (now - self.start) / self.done * (self.total - self.done)
        text = f"{self.what}: {self.done}/{self.total}"
        text += f", {left:.0f} s left" if self.done < self.total else f", {now - self.start:.0f} s"
        end = "\n" if self.done == self.total else ""
        if sys.stderr.isatty():
            print(f"\r{text:<60}", end=end, file=sys.stderr, flush=True)
        elif end:
            print(text, file=sys.stderr)


class Work:
    """The work file: key -> bytes. An empty value means that the server has nothing there."""

    PARALLEL = 6
    PER_SECOND = 15

    def __init__(self, path):
        self.path = path
        self.db = sqlite3.connect(path)
        self.db.execute("CREATE TABLE IF NOT EXISTS files (key TEXT PRIMARY KEY, data BLOB)")
        self.local = threading.local()
        self.lock = threading.Lock()
        self.next = 0.0

    def get(self, key):
        row = self.db.execute("SELECT data FROM files WHERE key = ?", (key,)).fetchone()
        return row and row[0]

    def put(self, key, data):
        self.db.execute("INSERT OR REPLACE INTO files VALUES (?, ?)", (key, data))

    def request(self, url, data=None):
        with self.lock:  # never more than PER_SECOND requests, whatever the number of threads
            wait = self.next - time.time()
            self.next = max(self.next, time.time()) + 1 / self.PER_SECOND
        if wait > 0:
            time.sleep(wait)
        if not hasattr(self.local, "session"):
            self.local.session = requests.Session()
            self.local.session.headers["User-Agent"] = USER_AGENT
        reason = ""
        for attempt in range(6):
            if attempt:
                time.sleep(2**attempt)
            try:
                answer = self.local.session.request("POST" if data else "GET", url, data=data, timeout=(15, 300))
            except requests.RequestException as error:
                reason = type(error).__name__
                continue
            if answer.status_code == 200:
                return answer.content
            if answer.status_code in (204, 404):
                return b""
            reason = f"HTTP {answer.status_code}"
            if answer.status_code not in (429, 500, 502, 503, 504):
                break
        raise Problem(f"{url.split('?')[0]} does not answer correctly ({reason}). Run the same command again later.")

    def download(self, what, wanted):
        """wanted: {key: url}. Only what is missing is asked."""
        missing = {key: url for key, url in wanted.items() if self.get(key) is None}
        if not missing:
            return
        progress = Progress(what, len(missing))
        pool = ThreadPoolExecutor(self.PARALLEL)
        try:
            for key, data in zip(missing, pool.map(self.request, missing.values())):
                self.put(key, data)
                progress.step()
                if progress.done % 50 == 0:
                    self.db.commit()
        finally:
            pool.shutdown(cancel_futures=True)
            self.db.commit()

    def close(self, keep):
        self.db.commit()
        self.db.close()
        if not keep:
            os.remove(self.path)


# ---------------------------------------------------------------------------------------------------------------------
# From a colour map to grays that the panel shows well: white ground, light gray forest, dark lines and text.


def long_shapes(mask, length):
    """Keeps the connected shapes at least this long: drops the halo of the letters and other crumbs."""
    labels, count = ndimage.label(mask, np.ones((3, 3)))
    keep = np.zeros(count + 1, bool)
    for i, (rows, columns) in enumerate(ndimage.find_objects(labels)):
        keep[i + 1] = max(rows.stop - rows.start, columns.stop - columns.start) >= length
    return keep[labels]


def enlarge(values, scale):
    if scale == 1:
        return values
    height, width = values.shape
    image = Image.fromarray(values.astype(np.float32))
    return np.asarray(image.resize((width * scale, height * scale), Image.Resampling.BICUBIC))


def tone(image, scale, plan_ign):
    """RGB picture -> array of grays, `scale` times larger."""
    rgb = np.asarray(image.convert("RGB"), np.float32)
    light = np.asarray(image.convert("L"), np.float32)
    height, width = light.shape

    # Every pixel is compared to the ground around it: relief shading and dark forests disappear.
    ground = ndimage.percentile_filter(ndimage.uniform_filter(light, 3)[::4, ::4], 65, 7)
    ground = ndimage.zoom(ndimage.gaussian_filter(ground, 1), 4, order=1, grid_mode=True, mode="nearest")
    ground = np.maximum(ground[:height, :width], 60)
    contrast = np.clip(enlarge(light / ground, scale) * 1.05, 0, 1)
    if not plan_ign:
        return (255 * contrast**1.8).astype(np.uint8)

    red, green, blue = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    forest = (green > red * 1.02) & (green > blue * 1.06) & (green < blue * 1.105)
    forest = ndimage.uniform_filter(forest.astype(np.float32), 11)

    # Contour lines (brown) stay light; paths (purple brown) and coloured names get darker.
    power = np.full(light.shape, 2.2, np.float32)
    power[(forest > 0.4) & (green - blue < 11)] = 4.5
    power[(red - blue > 18) & (green - blue > 8) & (red - green < 40)] = 1.6
    power[(red - green > 8) & (np.abs(green - blue) < 10)] = 4.5
    power[(red - green > 40) & (red < 215)] = 4
    power[(green - red > 25) & (green - blue > 25)] = 4
    power[(blue - red > 50) & (red < 150)] = 4

    # White or yellow roads would vanish on white ground: they are found by their colour and get a dark outline.
    no_lines = ndimage.grey_closing(light, (3, 3))
    text = ndimage.binary_dilation(rgb.max(2) < 90, iterations=2)
    white = (rgb.min(2) >= 225) & (no_lines - ndimage.grey_opening(no_lines, (9, 9)) > 12) & ~text
    border = (red > 235) & (red - green > 35) & (blue > 170)  # pink dashes, often drawn over a road
    white |= border & ndimage.binary_dilation(white, iterations=4)
    road = long_shapes(white | ((red > 225) & (green > 115) & (red - blue > 65)), 20)
    water = long_shapes((blue - red > 35) & (blue > 205) & (green > 185), 6)

    out = np.where(enlarge(forest, scale) > 0.5, 238, 255) * contrast ** enlarge(power, scale)
    ink = enlarge(light, scale) < 150
    for mask, fill, edge, thickness in ((water, 204, 110, 1), (road, 255, 60, scale)):
        mask = enlarge(mask, scale) > 0.45
        outline = ndimage.binary_dilation(mask, iterations=thickness) & ~mask
        outline = 255 - (255 - edge) * np.clip(ndimage.gaussian_filter(outline.astype(np.float32), 0.5) * 1.3, 0, 1)
        out = np.where(mask, np.where(ink, out, fill), np.minimum(out, outline))
    return np.clip(out, 0, 255).astype(np.uint8)


def png(gray):
    """Gray PNG with 4 bits per pixel (Pillow cannot write them)."""
    height, width = gray.shape
    levels = (gray.astype(np.uint16) * 15 + 127) // 255
    packed = (levels[:, ::2] << 4 | levels[:, 1::2]).astype(np.uint8)
    up = packed - np.vstack([np.zeros((1, packed.shape[1]), np.uint8), packed[:-1]])
    choices = []
    for kind, rows in ((0, packed), (2, up)):
        data = np.hstack([np.full((height, 1), kind, np.uint8), rows]).tobytes()
        choices.append(zlib.compress(data, 9))

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    header = struct.pack(">IIBBBBB", width, height, 4, 0, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", min(choices, key=len)) + chunk(b"IEND", b"")


def cut(gray, x0, y0, wanted):
    """The wanted tiles of a picture whose top left corner is the tile x0, y0."""
    for row in range(gray.shape[0] // TILE):
        for column in range(gray.shape[1] // TILE):
            if (x0 + column, y0 + row) in wanted:
                part = gray[row * TILE : (row + 1) * TILE, column * TILE : (column + 1) * TILE]
                yield x0 + column, y0 + row, png(part)


# ---------------------------------------------------------------------------------------------------------------------
# Drawing in several processes. Each one inherits the job, set before the start of the pool.

JOB = None


def run_job(block):
    return JOB(*block)


def draw(job, blocks, store, total):
    global JOB
    JOB = job
    progress = Progress("Drawing", total)
    ignore_stop = (signal.SIGINT, signal.SIG_IGN)  # Ctrl-C is for the main process
    with multiprocessing.get_context("fork").Pool(min(os.cpu_count() or 1, 8), signal.signal, ignore_stop) as pool:
        for zoom, tiles in pool.imap_unordered(run_job, blocks):
            for x, y, data in tiles:
                store(zoom, x, y, data)
                progress.step()


class RasterJob:
    """Draws from tiles already made (IGN, or a file of the user), found in the work file."""

    BLOCK = 4  # source tiles drawn together
    PAD = 32  # pixels of the neighbours, so that nothing shows at the edges

    def __init__(self, path, prefix, wanted, scale, plan_ign):
        self.path, self.prefix, self.wanted, self.scale, self.plan_ign = path, prefix, wanted, scale, plan_ign

    def sources(self, zoom):
        return {(x // self.scale, y // self.scale) for x, y in self.wanted[zoom]}, zoom - (self.scale == 2)

    def blocks(self):
        return sorted(
            {(zoom, x // self.BLOCK, y // self.BLOCK) for zoom in self.wanted for x, y in self.sources(zoom)[0]}
        )

    def __call__(self, zoom, bx, by):
        db = sqlite3.connect(self.path)
        x0, y0, size, pad = bx * self.BLOCK, by * self.BLOCK, self.BLOCK * TILE, self.PAD
        picture = Image.new("RGB", (size + 2 * pad, size + 2 * pad), "white")
        source_zoom, present = zoom - (self.scale == 2), set()
        for y in range(y0 - 1, y0 + self.BLOCK + 1):
            for x in range(x0 - 1, x0 + self.BLOCK + 1):
                key = f"{self.prefix}/{source_zoom}/{x}/{y}"
                row = db.execute("SELECT data FROM files WHERE key = ?", (key,)).fetchone()
                if not row or not row[0]:
                    continue
                try:
                    tile = Image.open(io.BytesIO(row[0])).convert("RGBA")
                except (OSError, ValueError):
                    continue
                if tile.size == (TILE, TILE):
                    picture.paste(tile, ((x - x0) * TILE + pad, (y - y0) * TILE + pad), tile)
                    present.add((x, y))
        db.close()
        s = self.scale
        gray = tone(picture, s, self.plan_ign)[pad * s : -pad * s, pad * s : -pad * s]
        wanted = {(x, y) for x, y in self.wanted[zoom] if (x // s, y // s) in present}
        return zoom, list(cut(gray, x0 * s, y0 * s, wanted))


# ---------------------------------------------------------------------------------------------------------------------
# Files of the user


class TileFile:
    """Raster tiles of a .mbtiles, .gpkg or .pmtiles file, in the usual Web Mercator grid."""

    def __init__(self, path):
        self.path = path
        self.credit = ""
        if not Path(path).is_file():
            raise Problem(f"{path}: file not found")
        with open(path, "rb") as file:
            start = file.read(16)
        if start.startswith(b"PMTiles"):
            self.open_pmtiles()
        elif start.startswith(b"SQLite format 3"):
            self.db = sqlite3.connect(f"{Path(path).absolute().as_uri()}?mode=ro", uri=True)
            try:
                names = {row[0] for row in self.db.execute("SELECT name FROM sqlite_master")}
            except sqlite3.DatabaseError as error:
                raise Problem(f"{path}: damaged file ({error})") from None
            if "gpkg_contents" in names:
                self.open_gpkg()
            elif "tiles" in names:
                self.open_mbtiles()
            else:
                raise Problem(f"{path}: this SQLite file is neither MBTiles nor GeoPackage")
        else:
            raise Problem(f"{path}: MBTiles, GeoPackage or PMTiles expected")
        self.check()

    def vector(self):
        raise Problem(
            f"{self.path}: vector tiles or shapes. Only maps already drawn (PNG, JPEG or WebP tiles) can be converted. "
            "Look for a 'raster' version, or use --source osm."
        )

    def open_mbtiles(self):
        info = dict(self.db.execute("SELECT name, value FROM metadata"))
        if info.get("format") in ("pbf", "mvt"):
            self.vector()
        self.credit = info.get("attribution") or ""
        self.zooms = {
            z: (lambda x, y, z=z: (z, x, 2**z - 1 - y))
            for (z,) in self.db.execute("SELECT DISTINCT zoom_level FROM tiles")
        }
        self.table = "tiles"

    def open_gpkg(self):
        tables = self.db.execute("SELECT table_name, srs_id FROM gpkg_contents WHERE data_type = 'tiles'").fetchall()
        if not tables:
            self.vector()
        codes = dict(self.db.execute("SELECT srs_id, organization_coordsys_id FROM gpkg_spatial_ref_sys"))
        usable = [name for name, srs in tables if codes.get(srs) in (3857, 900913)]
        if not usable:
            code = codes.get(tables[0][1])
            name = {2154: "Lambert 93", 4326: "WGS 84 degrees"}.get(code, f"EPSG:{code}")
            raise Problem(
                f"{self.path}: this map is in {name}, but the device needs Web Mercator (EPSG:3857). Convert it first "
                "with GDAL: gdalwarp -t_srs EPSG:3857 in.gpkg out.tif, then gdal_translate -of MBTILES out.tif "
                "out.mbtiles, then gdaladdo out.mbtiles 2 4 8"
            )
        self.table = usable[0]
        left, top = self.db.execute(
            "SELECT min_x, max_y FROM gpkg_tile_matrix_set WHERE table_name = ?", (self.table,)
        ).fetchone()
        self.zooms = {}
        for level, pixel, width in self.db.execute(
            "SELECT zoom_level, pixel_x_size, tile_width FROM gpkg_tile_matrix WHERE table_name = ?", (self.table,)
        ):
            span = pixel * width
            zoom = math.log2(WORLD_M / span)
            dx, dy = (left + WORLD_M / 2) / span, (WORLD_M / 2 - top) / span
            if max(abs(v - round(v)) for v in (zoom, dx, dy)) < 0.01:
                self.zooms[round(zoom)] = lambda x, y, n=level, dx=round(dx), dy=round(dy): (n, x - dx, y - dy)
        if not self.zooms:
            raise Problem(f"{self.path}: its tiles do not follow the usual web map grid (GoogleMapsCompatible)")

    def open_pmtiles(self):
        from pmtiles.reader import MmapSource, Reader, all_tiles
        from pmtiles.tile import TileType

        source = MmapSource(open(self.path, "rb"))
        reader = Reader(source)
        header = reader.header()
        if header["tile_type"] not in (TileType.PNG, TileType.JPEG, TileType.WEBP):
            self.vector()
        self.credit = reader.metadata().get("attribution") or ""
        self.db = None
        self.reader = reader
        self.index = {}
        for (z, x, y), _ in all_tiles(source):
            self.index.setdefault(z, set()).add((x, y))
        self.zooms = self.index

    def tiles(self, zoom):
        """All the tiles of a zoom."""
        if zoom not in self.zooms:
            return set()
        if not self.db:
            return self.index[zoom]
        level, x0, y0 = self.zooms[zoom](0, 0)
        rows = self.db.execute(f'SELECT tile_column, tile_row FROM "{self.table}" WHERE zoom_level = ?', (level,))
        if self.table == "tiles" and y0 == 2**zoom - 1:
            return {(x, y0 - y) for x, y in rows}
        return {(x - x0, y - y0) for x, y in rows}

    def read(self, zoom, x, y):
        if not self.db:
            return self.reader.get(zoom, x, y)
        row = self.db.execute(
            f'SELECT tile_data FROM "{self.table}" WHERE zoom_level = ? AND tile_column = ? AND tile_row = ?',
            self.zooms[zoom](x, y),
        ).fetchone()
        return row and row[0]

    def check(self):
        """Looks at one tile: what the file says about itself is not always true."""
        for zoom in sorted(self.zooms, reverse=True):
            for x, y in self.tiles(zoom):
                try:
                    size = Image.open(io.BytesIO(self.read(zoom, x, y))).size
                except (OSError, ValueError, TypeError):
                    self.vector()
                if size != (TILE, TILE):
                    raise Problem(f"{self.path}: tiles of {size[0]} x {size[1]} pixels, only 256 x 256 is supported")
                return
        raise Problem(f"{self.path}: no tile in this file")


# ---------------------------------------------------------------------------------------------------------------------
# OpenStreetMap data

PLACE_QUERY = """
nwr[tourism~"^(alpine_hut|wilderness_hut)$"]({box});
nwr[amenity=shelter][shelter_type!~"public_transport"]({box});
nwr[amenity=drinking_water]({box});
nwr[natural=spring][drinking_water=yes]({box});
"""
MAP_QUERY = (
    """
way[highway][highway!~"^(proposed|construction|corridor|elevator|platform)$"]({box});
way[waterway~"^(river|stream|canal)$"]({box});
way[natural~"^(water|wood|glacier|cliff)$"]({box});
way[landuse~"^(forest|reservoir)$"]({box});
way[building]({box});
way[railway~"^(rail|narrow_gauge|funicular|light_rail)$"]({box});
way[aerialway]({box});
rel[type=multipolygon][natural~"^(water|wood|glacier)$"]({box});
rel[type=multipolygon][landuse~"^(forest|reservoir)$"]({box});
node[natural~"^(peak|saddle)$"]({box});
node[mountain_pass=yes]({box});
node[place]({box});
"""
    + PLACE_QUERY
)


class Osm:
    """Nodes, ways and relations read from OpenStreetMap XML."""

    def __init__(self):
        self.nodes, self.node_tags, self.ways, self.relations = {}, {}, {}, {}

    def read(self, file):
        try:
            for _, e in ET.iterparse(file):
                if e.tag not in ("node", "way", "relation"):
                    continue
                key = int(e.get("id"))
                tags = {t.get("k"): t.get("v") for t in e.iterfind("tag")}
                if e.tag == "node" and e.get("lat"):
                    self.nodes[key] = float(e.get("lat")), float(e.get("lon"))
                    if tags:
                        self.node_tags[key] = tags
                elif e.tag == "way":
                    if tags or key not in self.ways:
                        self.ways[key] = [int(n.get("ref")) for n in e.iterfind("nd")], tags
                elif e.tag == "relation":
                    members = [int(m.get("ref")) for m in e.iterfind("member") if m.get("type") == "way"]
                    self.relations[key] = members, tags
                e.clear()
        except (ET.ParseError, ValueError, TypeError) as error:
            raise Problem(f"OpenStreetMap data cannot be read ({error})") from None

    def line(self, refs):
        points = [self.nodes[ref] for ref in refs if ref in self.nodes]
        return world(*np.array(points).T) if len(points) > 1 else None

    def rings(self, members):
        """Joins the ways of a multipolygon. The rings cut by the edge of the data are left out."""
        parts = [self.ways[m][0] for m in members if m in self.ways and len(self.ways[m][0]) > 1]
        ends = {}
        for i, part in enumerate(parts):
            for end in (part[0], part[-1]):
                ends.setdefault(end, []).append(i)
        used, rings = set(), []
        for i, part in enumerate(parts):
            if i in used:
                continue
            used.add(i)
            ring = list(part)
            while ring[0] != ring[-1]:
                following = next((j for j in ends[ring[-1]] if j not in used), None)
                if following is None:
                    break
                used.add(following)
                other = parts[following]
                ring += other[1:] if other[0] == ring[-1] else other[-2::-1]
            if ring[0] == ring[-1] and (line := self.line(ring)) is not None:
                rings.append(line)
        return rings

    def shapes(self):
        """(tags, lines, position) of everything that has tags."""
        for key, tags in self.node_tags.items():
            yield tags, [], world(*self.nodes[key])
        for refs, tags in self.ways.values():
            if tags and (line := self.line(refs)) is not None:
                yield tags, [line], (line.min(0) + line.max(0)) / 2
        for members, tags in self.relations.values():
            if tags and (rings := self.rings(members)):
                ring = max(rings, key=lambda r: np.prod(np.ptp(r, axis=0)))
                yield tags, rings, (ring.min(0) + ring.max(0)) / 2


def overpass(work, what, query, tiles):
    """Asks the Overpass API for the area of these zoom 13 tiles, in pieces of about 20 km, one after the other."""
    osm = Osm()
    west, south, east, north = bounds(tiles, 13)
    columns, rows = math.ceil((east - west) / 0.3), math.ceil((north - south) / 0.2)
    queries = []
    for i in range(columns):
        for j in range(rows):
            w, e = (west + (east - west) * k / columns for k in (i, i + 1))
            s, n = (south + (north - south) * k / rows for k in (j, j + 1))
            if tiles & tiles_in_box((w, s, e, n), 13):
                box = f"{s:.5f},{w:.5f},{n:.5f},{e:.5f}"
                queries.append(f"[out:xml][timeout:180];({query.format(box=box)});out body;>;out skel qt;")
    progress = Progress(what, len(queries))
    for text in queries:
        data = work.get(text)
        if data is None:
            for attempt in range(4):
                data = work.request(OVERPASS_URL, {"data": text})
                if b"<remark>" not in data[-1000:]:  # an error in the middle of the answer
                    break
                time.sleep(20 * (attempt + 1))
            else:
                raise Problem("The Overpass server is too busy. Run the same command again later.")
            work.put(text, data)
            work.db.commit()
        osm.read(io.BytesIO(data))
        progress.step()
    return osm


# ---------------------------------------------------------------------------------------------------------------------
# Huts, shelters and water


def number(text):
    found = re.match(r"\s*(\d+)", str(text or ""))
    return int(found[1]) if found else 0


def readable(tags):
    """A name in our alphabet, if there is one."""
    for key in ("name", "name:en", "int_name", "name:fr"):
        name = tags.get(key, "").strip()
        if name and all(ord(c) < 0x250 or 0x2010 <= ord(c) < 0x2030 for c in name):
            return name
    return ""


def place_from_osm(tags):
    """(kind, name, altitude, note) or None."""
    hut, water = tags.get("tourism"), tags.get("amenity") == "drinking_water" or tags.get("drinking_water") == "yes"
    if tags.get("access") in ("private", "no") or "abandoned" in tags:
        return None
    note = []
    if hut == "alpine_hut":
        kind, default = "hut", "Hut"
        note.append("Guarded in season")
    elif hut == "wilderness_hut":
        kind, default = "hut", "Unguarded hut"
        note.append("Unguarded")
    elif tags.get("amenity") == "shelter" and tags.get("shelter_type") != "public_transport":
        kind, default = "shelter", "Shelter"
        note.append({"basic_hut": "Basic hut", "lean_to": "Lean-to", "rock_shelter": "Rock shelter"}.get(
            tags.get("shelter_type"), "Shelter"))  # fmt: skip
    elif water and (tags.get("amenity") == "drinking_water" or tags.get("natural") == "spring"):
        kind, default = "water", "Drinking water"
        note.append("Spring" if tags.get("natural") == "spring" else "Drinking water")
        if tags.get("seasonal") not in (None, "no"):
            note.append("seasonal")
    else:
        return None
    if beds := number(tags.get("capacity:beds") or tags.get("beds") or tags.get("capacity")):
        note.append(f"{beds} places")
    if phone := tags.get("phone") or tags.get("contact:phone"):
        note.append("tel. " + phone.split(";")[0].strip())
    return kind, readable(tags) or default, number(tags.get("ele")), ", ".join(note)


def phone_in(text):
    """The number of the hut in a free text: a line that talks about the hut first, never a private number."""
    found = []
    for line in text.splitlines():
        for match in re.finditer(r"(?:\+\d{2}[ .]?(?:\(0\))?|\b0)[ .]?\d(?:[ .]?\d){7,9}\b", line):
            before = line[: match.start()].lower().rpartition(" ou ")[2]
            if "priv" not in before:
                found.append(("refuge" not in before and "réserv" not in before, len(found), match[0].strip()))
    return min(found)[2] if found else ""


def place_from_refuges(point):
    p = point["properties"]
    info = p.get("info_comp") or {}
    if (p.get("etat") or {}).get("id") in ("fermeture", "detruit"):
        return None

    def yes(key):
        return str((info.get(key) or {}).get("valeur", "")).lower().startswith("oui")

    kind, first = {
        7: ("hut", "Unguarded"),
        9: ("hut", "Hostel"),
        10: ("hut", "Guarded in season"),
        23: ("water", "Water point"),
        29: ("shelter", "Natural shelter"),
    }[p["type"]["id"]]
    note = [first]
    if kind != "water":
        if beds := number((p.get("places") or {}).get("valeur")):
            note.append(f"{beds} places")
        note += [
            text for key, text in (("poele", "stove"), ("cheminee", "fireplace"), ("eau", "water nearby")) if yes(key)
        ]
        if phone := phone_in((p.get("proprio") or {}).get("valeur") or ""):
            note.append("tel. " + phone)
    name = p["nom"].strip()
    lon, lat = point["geometry"]["coordinates"][:2]
    return kind, name[:1].upper() + name[1:], lat, lon, int(p["coord"].get("alt") or 0), ", ".join(note)


def merge_places(osm, refuges, tiles):
    """refuges.info first (more details), then what only OpenStreetMap has."""
    rows = []
    for point in refuges:
        if row := place_from_refuges(point):
            rows.append(row)
    for tags, _, position in osm.shapes():
        if place := place_from_osm(tags):
            kind, name, altitude, note = place
            lat, lon = lat_lon(*position)
            limit = 30 if kind == "water" else 150
            if not any(
                (r[0] == "water") == (kind == "water")
                and math.hypot(r[2] - lat, (r[3] - lon) * math.cos(math.radians(lat))) * 111320 < limit
                for r in rows
            ):
                rows.append((kind, name, round(lat, 6), round(lon, 6), altitude, note))
    return [r for r in rows if tuple(int(v) for v in world(r[2], r[3]) * 2**13) in tiles]


def refuges_info(work, tiles):
    box = [f"{v:.4f}" for v in bounds(tiles, 13)]
    url = REFUGES_URL.format(*box)
    work.download("Huts of refuges.info", {url: url})
    try:
        return json.loads(work.get(url) or b"{}").get("features", [])
    except ValueError:
        return []


# ---------------------------------------------------------------------------------------------------------------------
# Drawing OpenStreetMap data, as SVG pictures turned into pixels by resvg

FORESTS, WATERS, GLACIERS, BUILDINGS, CONTOURS, BOLD_CONTOURS, STREAMS, RIVERS, CLIFFS, RAILS, LIFTS = range(11)
PATHS, TRACKS, MINOR, MEDIUM, MAJOR = range(11, 16)
AREAS = (FORESTS, WATERS, GLACIERS, BUILDINGS)

ROADS = {
    **dict.fromkeys(("motorway", "trunk", "primary", "motorway_link", "trunk_link", "primary_link"), MAJOR),
    **dict.fromkeys(("secondary", "tertiary", "secondary_link", "tertiary_link"), MEDIUM),
    **dict.fromkeys(("unclassified", "residential", "living_street", "service", "road", "pedestrian"), MINOR),
    "track": TRACKS,
    **dict.fromkeys(("path", "footway", "steps", "bridleway", "cycleway"), PATHS),
}


def line_layer(tags):
    """The layer that shows an object, or None."""
    if tags.get("tunnel") not in (None, "no") or tags.get("area") == "yes":
        return None
    if road := ROADS.get(tags.get("highway")):
        hidden = tags.get("service") in ("parking_aisle", "driveway") or tags.get("footway") in ("sidewalk", "crossing")
        return None if hidden else road
    natural = tags.get("natural")
    if natural == "wood" or tags.get("landuse") == "forest":
        return FORESTS
    if natural == "water" or tags.get("landuse") == "reservoir":
        return WATERS
    if natural == "glacier":
        return GLACIERS
    if natural == "cliff":
        return CLIFFS
    if tags.get("building", "no") != "no":
        return BUILDINGS
    if waterway := tags.get("waterway"):
        return {"river": RIVERS, "canal": RIVERS, "stream": STREAMS}.get(waterway)
    if tags.get("railway") in ("rail", "narrow_gauge", "funicular", "light_rail"):
        return RAILS
    if tags.get("aerialway") in ("cable_car", "gondola", "chair_lift", "mixed_lift"):
        return LIFTS
    return None


def styles(zoom):
    """(layer, SVG attributes) from the bottom to the top. Widths in pixels of the panel (0.11 mm)."""
    step = zoom - 13

    def line(gray, width, more=""):
        return f'fill="none" stroke="rgb({gray},{gray},{gray})" stroke-width="{width}" stroke-linejoin="round" {more}'

    result = [
        (FORESTS, 'fill="#eeeeee" fill-rule="evenodd"'),
        (GLACIERS, 'fill="#ffffff" fill-rule="evenodd" stroke="#999999" stroke-width="2" stroke-dasharray="2 5"'),
        (CONTOURS, line(170, 1.3)),
        (BOLD_CONTOURS, line(136, 2)),
        (STREAMS, line(119, (1, 1.5, 2, 2.5)[step], 'stroke-dasharray="14 4"')),
        (RIVERS, line(119, (3, 4, 5, 6)[step])),
        (WATERS, 'fill="#cccccc" fill-rule="evenodd" stroke="#666666" stroke-width="1.5"'),
        (CLIFFS, line(85, 2, 'stroke-dasharray="2 3"')),
    ]
    if zoom >= 14:
        result.append((BUILDINGS, 'fill="#888888" fill-rule="evenodd"'))
    else:
        result = [r for r in result if r[0] not in (STREAMS, CLIFFS)] + [(MINOR, line(119, 1.8))]
    dash = 'stroke-dasharray="{}"'.format(("5 4", "7 5", "9 5", "10 6")[step])
    result += [
        (LIFTS, line(102, 1.5)),
        (LIFTS, line(102, 7, 'stroke-dasharray="2 38"')),
        (PATHS, line(17, (2, 2.5, 3, 3)[step], dash)),
        (TRACKS, line(34, (1.8, 2.5, 3, 3.5)[step])),
        (RAILS, line(68, 2)),
        (RAILS, line(68, 8, 'stroke-dasharray="2 14"')),
    ]
    widths = {MINOR: (0, 6, 9, 12), MEDIUM: (6, 9, 12, 15), MAJOR: (9, 11, 14, 18)}
    result += [
        (layer, line(51, width[step], 'stroke-linecap="round"')) for layer, width in widths.items() if width[step]
    ]
    result += [
        (layer, line(255, width[step] - 4, 'stroke-linecap="round"')) for layer, width in widths.items() if width[step]
    ]
    return result


def clip(ring, box):
    """The part of a polygon inside x0, y0, x1, y1 (Sutherland-Hodgman)."""
    for axis, limit, sign in ((0, box[0], 1), (1, box[1], 1), (0, box[2], -1), (1, box[3], -1)):
        if len(ring) < 3:
            return ring[:0]
        distance = (ring[:, axis] - limit) * sign
        after, distance_after = np.roll(ring, -1, 0), np.roll(distance, -1)
        inside, crosses = distance >= 0, (distance >= 0) != (distance_after >= 0)
        step = np.where(crosses, distance / np.where(crosses, distance - distance_after, 1), 0)[:, None]
        both = np.stack([ring, ring + (after - ring) * step], 1).reshape(-1, 2)
        ring = both[np.stack([inside, crosses], 1).ravel()]
    return ring


def path_data(points, close):
    points = np.round(points, 1)
    keep = np.ones(len(points), bool)
    keep[1:] = np.abs(np.diff(points, axis=0)).max(1) >= 0.4
    keep[-1] = True
    text = "M" + " ".join(f"{x:g},{y:g}" for x, y in points[keep])
    return text + "Z" if close else text


class Layers:
    """Lines grouped by layer, with their boxes to find quickly those of a tile."""

    def __init__(self):
        self.shapes = {}

    def add(self, layer, lines):
        self.shapes.setdefault(layer, []).append(lines)

    def freeze(self):
        self.boxes = {}
        for layer, shapes in self.shapes.items():
            low = [np.min([line.min(0) for line in lines], 0) for lines in shapes]
            high = [np.max([line.max(0) for line in lines], 0) for lines in shapes]
            self.boxes[layer] = np.hstack([low, high])

    def path(self, layer, box, scale, origin):
        """SVG path of what crosses the box, in pixels from the origin."""
        if layer not in self.shapes:
            return ""
        b = self.boxes[layer]
        found = np.nonzero((b[:, 0] < box[2]) & (b[:, 2] > box[0]) & (b[:, 1] < box[3]) & (b[:, 3] > box[1]))[0]
        close, parts = layer in AREAS, []
        for i in found:
            for line in self.shapes[layer][i]:
                if close:
                    line = clip(line, box)
                if len(line) > 1:
                    parts.append(path_data(line * scale - origin, close))
        return "".join(parts)


INTERVALS = {13: (100, 500), 14: (100, 500), 15: (40, 200), 16: (20, 100)}  # between contour lines, bold ones
FLAT_INTERVALS = {13: (20, 100), 14: (20, 100), 15: (10, 50), 16: (10, 50)}


def contours(work, layers, tiles, zooms):
    """Adds the contour lines and returns the places for their altitudes: (x, y, angle, text)."""
    from contourpy import contour_generator

    zoom = 12
    wanted = {(x // 2 + i, y // 2 + j) for x, y in tiles for i in (-1, 0, 1) for j in (-1, 0, 1)}
    urls = {f"elevation/{zoom}/{x}/{y}": ELEVATION_URL.format(z=zoom, x=x, y=y) for x, y in wanted}
    work.download("Elevation", urls)
    x0, y0 = min(x for x, _ in wanted), min(y for _, y in wanted)
    x1, y1 = max(x for x, _ in wanted) + 1, max(y for _, y in wanted) + 1
    ground = np.zeros(((y1 - y0) * TILE, (x1 - x0) * TILE), np.float32)
    missing = np.ones(ground.shape, bool)
    for x, y in wanted:
        if data := work.get(f"elevation/{zoom}/{x}/{y}"):
            rgb = np.asarray(Image.open(io.BytesIO(data)).convert("RGB"), np.float32)
            place = slice((y - y0) * TILE, (y - y0 + 1) * TILE), slice((x - x0) * TILE, (x - x0 + 1) * TILE)
            ground[place] = rgb[..., 0] * 256 + rgb[..., 1] + rgb[..., 2] / 256 - 32768
            missing[place] = False
    if missing.all():
        return {}
    ground = ndimage.gaussian_filter(ground, 1.5)
    lowest, highest = np.percentile(ground[~missing], (1, 99))
    generator = contour_generator(z=np.ma.array(ground, mask=missing))
    intervals = FLAT_INTERVALS if highest - lowest < 400 else INTERVALS
    result, scale = {}, 2.0**zoom * TILE
    for interval, bold in {intervals[z] for z in zooms}:
        numbers = []
        for level in range(math.ceil(lowest / interval) * interval, int(highest) + 1, interval):
            layer = BOLD_CONTOURS if level % bold == 0 else CONTOURS
            for line in generator.lines(level):
                if len(line) < 12:
                    continue
                line = (line + 0.5 + (x0 * TILE, y0 * TILE)) / scale
                for start in range(0, len(line) - 1, 60):
                    layers.add((interval, layer), [line[start : start + 61]])
                if layer == BOLD_CONTOURS:
                    for i in range(20, len(line) - 20, 40):
                        dx, dy = line[i + 3] - line[i - 3]
                        angle = (math.degrees(math.atan2(dy, dx)) + 90) % 180 - 90
                        numbers.append((*line[i], angle, str(level)))
        result |= {z: (interval, numbers) for z in zooms if intervals[z][0] == interval}
    return result


ICONS = {
    "hut": '<path d="M0-13L14 0H10V12H-10V0H-14Z" fill="#000" stroke="#fff" stroke-width="2"/>'
    '<path d="M-3 12V3H3V12Z" fill="#fff"/>',
    "shelter": '<path d="M-13 1L0-11L13 1M-9 0V11M9 0V11" fill="none" stroke="#fff" stroke-width="7"/>'
    '<path d="M-13 1L0-11L13 1M-9 0V11M9 0V11" fill="none" stroke="#000" stroke-width="3"/>',
    "water": '<path d="M0-13C4-6 8-2 8 4A8 8 0 0 1-8 4C-8-2-4-6 0-13Z" fill="#fff" stroke="#000" stroke-width="2.5"/>',
    "peak": '<path d="M0-9L9 7H-9Z" fill="#000" stroke="#fff" stroke-width="2"/>',
    "pass": '<path d="M-10-6Q0 8 10-6" fill="none" stroke="#fff" stroke-width="7"/>'
    '<path d="M-10-6Q0 8 10-6" fill="none" stroke="#000" stroke-width="3"/>',
}
TOWNS = {"city": (0, 13, 34), "town": (1, 13, 32), "village": (2, 13, 28), "hamlet": (5, 14, 24)}
TOWNS |= dict.fromkeys(("suburb", "quarter", "neighbourhood"), (6, 15, 24))
TOWNS |= dict.fromkeys(("isolated_dwelling", "farm"), (8, 15, 22)) | {"locality": (9, 15, 22)}


def label_of(tags, lines, layer):
    """(priority, order, first zoom, size, icon, text) of the most useful label, or None."""
    name, altitude = readable(tags), number(tags.get("ele"))
    size = float(np.prod(np.ptp(lines[0], axis=0))) if lines else 0
    place = place_from_osm(tags)
    if place and place[0] == "hut":
        text = place[1] + (f" {altitude}" if altitude else "")
        return 3, 0, 13, 23, "hut", text
    if place:
        return 7, 0, 14 if place[0] == "shelter" else 15, 22, place[0], name if place[0] == "shelter" else ""
    if tags.get("place") in TOWNS and name:
        priority, zoom, height = TOWNS[tags["place"]]
        return priority, 0, zoom, height, "", name
    if tags.get("natural") == "peak" and (name or altitude):
        return 4, -altitude, 13 if name else 15, 22, "peak", f"{name} {altitude or ''}".strip()
    if (tags.get("natural") == "saddle" or tags.get("mountain_pass") == "yes") and name:
        return 4, -altitude + 500, 14, 22, "pass", f"{name} {altitude or ''}".strip()
    if layer in (WATERS, GLACIERS) and name:
        return 6, -size, 14, 22, "", name
    if layer == RIVERS and name:
        return 9, -size, 14, 22, "", name
    return None


class OsmJob:
    BLOCK = 4  # tiles drawn together
    PAD = 24

    def __init__(self, osm, wanted, work, with_contours):
        import font_source_sans_pro as font

        self.wanted, self.layers, self.labels, self.intervals = wanted, Layers(), {}, {}
        folder = Path(font.__file__).parent
        self.fonts = [str(next(folder.rglob(f"SourceSansPro-{style}.ttf"))) for style in ("Semibold", "SemiboldIt")]
        labels = []
        for tags, lines, position in osm.shapes():
            layer = line_layer(tags) if lines else None
            if layer is not None:
                if layer in AREAS:
                    lines = [line for line in lines if (line[0] == line[-1]).all()]
                if lines:
                    self.layers.add(layer, lines)
            if label := label_of(tags, lines, layer):
                if layer == RIVERS:
                    position = lines[0][len(lines[0]) // 2]
                labels.append((*label, tuple(position), layer in (RIVERS, WATERS, GLACIERS)))
        labels.sort(key=lambda label: label[:2])
        altitudes = {}
        if with_contours:
            altitudes = contours(work, self.layers, tiles_at(wanted, 13), wanted)
        self.layers.freeze()
        for zoom in wanted:
            self.intervals[zoom], numbers = altitudes.get(zoom, (0, []))
            self.labels[zoom] = self.place_labels(zoom, labels, numbers)

    def place_labels(self, zoom, labels, altitudes):
        """Decides once for the whole zoom, so that no name is cut between two tiles. Most important first."""
        from PIL import ImageFont

        fonts, scale, taken, seen, result = {}, 2.0**zoom * TILE, {}, {}, []

        def cells(box):
            for i in range(int(box[0]) // 128, int(box[2]) // 128 + 1):
                for j in range(int(box[1]) // 128, int(box[3]) // 128 + 1):
                    yield i, j

        def free(box):
            return not any(
                box[0] < b[2] and box[2] > b[0] and box[1] < b[3] and box[3] > b[1]
                for cell in cells(box)
                for b in taken.get(cell, ())
            )

        def take(box):
            for cell in cells(box):
                taken.setdefault(cell, []).append(box)

        def covered(box):
            corners = ((box[0], box[1]), (box[2], box[1]), (box[0], box[3]), (box[2], box[3]))
            return all((int(x) // TILE, int(y) // TILE) in self.wanted[zoom] for x, y in corners)

        shown = [label for label in labels if zoom >= label[2]]
        for label in shown:  # the icons of huts and water stay even without room for the name
            if label[4] in ("hut", "shelter", "water"):
                x, y = np.array(label[6]) * scale
                take((x - 14, y - 14, x + 14, y + 14))
        for _, _, _, size, icon, text, position, italic in shown:
            x, y = np.array(position) * scale
            kept = icon in ("hut", "shelter", "water")
            if icon and not kept and not free((x - 10, y - 10, x + 10, y + 10)):
                continue
            spots = [box for box in seen.get(text, ()) if math.hypot(box[0] - x, box[1] - y) < 700]
            if (int(x) // TILE, int(y) // TILE) not in self.wanted[zoom] or (spots and not kept):
                continue
            svg, area = "", (x - 16, y - 16, x + 16, y + 16)
            if text:
                key = size, italic
                if key not in fonts:
                    fonts[key] = ImageFont.truetype(self.fonts[italic], size)
                rows = [text]
                if len(text) > 15 and " " in text:
                    spaces = [i for i, c in enumerate(text) if c == " "]
                    middle = min(spaces, key=lambda i: abs(i - len(text) / 2))
                    rows = [text[:middle], text[middle + 1 :]]
                width = max(fonts[key].getlength(row) for row in rows)
                height = size * len(rows)
                offsets = [(0, 0)]
                if icon:
                    side, over = 15 + width / 2, 15 + height / 2
                    offsets = [(side, 0), (-side, 0), (0, -over), (0, over), (side, -over / 2), (side, over / 2)]
                for dx, dy in offsets:
                    cx, cy = x + dx, y + dy
                    box = cx - width / 2 - 3, cy - height / 2 - 1, cx + width / 2 + 3, cy + height / 2 + 1
                    if free(box) and covered(box):
                        take(box)
                        style = ' font-style="italic"' if italic else ""
                        for i, row in enumerate(rows):
                            baseline = cy - height / 2 + size * (i + 0.78)
                            svg += (
                                f'<text x="{cx:.1f}" y="{baseline:.1f}" font-size="{size}"{style}>{escape(row)}</text>'
                            )
                        area = (
                            min(area[0], box[0] - 4),
                            min(area[1], box[1] - 4),
                            max(area[2], box[2] + 4),
                            max(area[3], box[3] + 4),
                        )
                        seen.setdefault(text, []).append((x, y))
                        break
            if icon and (svg or kept):
                svg += f'<g transform="translate({x:.1f} {y:.1f})">{ICONS[icon]}</g>'
                if not kept:
                    take((x - 10, y - 10, x + 10, y + 10))
            if svg:
                result.append((area, svg))
        for wx, wy, angle, text in altitudes:
            x, y = wx * scale, wy * scale
            box = x - 30, y - 30, x + 30, y + 30
            if (int(x) // TILE, int(y) // TILE) in self.wanted[zoom] and free(box):
                if all(math.hypot(a - x, b - y) > 330 for a, b in seen.get("contour", ())):
                    seen.setdefault("contour", []).append((x, y))
                    take(box)
                    turn = f"translate({x:.1f} {y:.1f}) rotate({angle:.0f})"
                    result.append((box, f'<text transform="{turn}" y="7" font-size="20" fill="#555">{text}</text>'))
        return result

    def blocks(self):
        return sorted({(z, x // self.BLOCK, y // self.BLOCK) for z, tiles in self.wanted.items() for x, y in tiles})

    def __call__(self, zoom, bx, by):
        import resvg_py

        scale, size, pad = 2.0**zoom * TILE, self.BLOCK * TILE, self.PAD
        left, top = bx * size, by * size
        box = [v / scale for v in (left - pad, top - pad, left + size + pad, top + size + pad)]
        svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}">']
        for layer, style in styles(zoom):
            key = (self.intervals[zoom], layer) if layer in (CONTOURS, BOLD_CONTOURS) else layer
            if data := self.layers.path(key, box, scale, (left, top)):
                svg.append(f'<path d="{data}" {style}/>')
        svg.append(
            f'<g transform="translate({-left} {-top})" font-family="Source Sans Pro" font-weight="600" '
            'text-anchor="middle" stroke-linejoin="round" paint-order="stroke">'
        )
        for area, text in self.labels[zoom]:
            if area[0] < left + size and area[2] > left and area[1] < top + size and area[3] > top:
                svg.append(text.replace("<text ", '<text stroke="#fff" stroke-width="5" '))
        svg.append("</g></svg>")
        data = resvg_py.svg_to_bytes("".join(svg), background="#ffffff", skip_system_fonts=True, font_files=self.fonts)
        gray = np.asarray(Image.open(io.BytesIO(bytes(data))).convert("L"))
        return zoom, list(cut(gray, bx * self.BLOCK, by * self.BLOCK, self.wanted[zoom]))


# ---------------------------------------------------------------------------------------------------------------------
# The map file


def tiles_at(wanted, zoom):
    """The tiles of another zoom that cover the same area."""
    most = max(wanted)
    if zoom >= most:
        n = 2 ** (zoom - most)
        return {(x * n + i, y * n + j) for x, y in wanted[most] for i in range(n) for j in range(n)}
    return {(x >> (most - zoom), y >> (most - zoom)) for x, y in wanted[most]}


class MapFile:
    def __init__(self, path):
        self.path, self.part = Path(path), Path(f"{path}.part")
        self.part.unlink(missing_ok=True)
        self.db = sqlite3.connect(self.part)
        self.db.executescript("""
            PRAGMA journal_mode = OFF;
            CREATE TABLE metadata (name TEXT, value TEXT);
            CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB);
            CREATE TABLE places (kind TEXT, name TEXT, lat REAL, lon REAL, ele INTEGER, note TEXT);
        """)
        self.count = 0

    def add(self, zoom, x, y, data):
        self.db.execute("INSERT INTO tiles VALUES (?, ?, ?, ?)", (zoom, x, 2**zoom - 1 - y, data))
        self.count += 1

    def finish(self, info, places):
        self.db.execute("CREATE UNIQUE INDEX tile_index ON tiles (zoom_level, tile_column, tile_row)")
        self.db.executemany("INSERT INTO metadata VALUES (?, ?)", info.items())
        self.db.executemany("INSERT INTO places VALUES (?, ?, ?, ?, ?, ?)", places)
        self.db.commit()
        self.db.execute("VACUUM")
        self.db.close()
        self.part.replace(self.path)


def preview(path, prefix):
    """What the screen shows at the centre of the map: one picture of 540 x 960 pixels for each zoom."""
    db = sqlite3.connect(path)
    lon, lat = map(float, db.execute("SELECT value FROM metadata WHERE name = 'center'").fetchone()[0].split(",")[:2])
    for (zoom,) in db.execute("SELECT DISTINCT zoom_level FROM tiles ORDER BY 1").fetchall():
        left, top = (world(lat, lon) * 2**zoom * TILE).astype(int) - (270, 480)
        picture = Image.new("L", (540, 960), 255)
        for x in range(left // TILE, (left + 539) // TILE + 1):
            for y in range(top // TILE, (top + 959) // TILE + 1):
                row = db.execute(
                    "SELECT tile_data FROM tiles WHERE zoom_level = ? AND tile_column = ? AND tile_row = ?",
                    (zoom, int(x), int(2**zoom - 1 - y)),
                ).fetchone()
                if row:
                    picture.paste(Image.open(io.BytesIO(row[0])).convert("L"), (x * TILE - left, y * TILE - top))
        picture.save(f"{prefix}-{zoom}.png")
    db.close()


# ---------------------------------------------------------------------------------------------------------------------


def arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    where = parser.add_argument_group("area (one of the three)").add_mutually_exclusive_group()
    where.add_argument("--around", metavar="LAT,LON", help="a circle around a point")
    where.add_argument("--route", metavar="FILE.gpx", help="along a route")
    where.add_argument("--bbox", metavar="W,S,E,N", help="a rectangle, in degrees")
    parser.add_argument("--radius", type=float, default=8, metavar="KM", help="with --around (default: 8)")
    parser.add_argument("--margin", type=float, default=2, metavar="KM", help="with --route (default: 2)")
    parser.add_argument("--zooms", default="13-16", metavar="MIN-MAX", help="13 to 16 (default: 13-16)")
    parser.add_argument(
        "--source", choices=("ign", "osm"), default="ign", help="ign: France only (default). osm: the world"
    )
    parser.add_argument(
        "--osm-file", metavar="FILE.osm", help="data exported from openstreetmap.org, instead of a download"
    )
    parser.add_argument("--from", dest="file", metavar="FILE", help="convert a .mbtiles, .gpkg or .pmtiles file")
    parser.add_argument("--double", action=argparse.BooleanOptionalAction, help="enlarge the drawing twice, to read the "
                        "names on the small screen (default: yes for ign, no with --from)")  # fmt: skip
    parser.add_argument("--no-contours", action="store_true", help="osm: no contour lines")
    parser.add_argument("--no-places", action="store_true", help="no list of huts, shelters and water")
    parser.add_argument("--name", help="name shown by the device (default: name of the file)")
    parser.add_argument("--preview", metavar="PREFIX", help="also write PREFIX-13.png… as seen on the screen")
    parser.add_argument(
        "--keep-downloads", action="store_true", help="keep the .work file, to make the map again faster"
    )
    parser.add_argument("-o", "--output", default="map.mbtiles", metavar="FILE", help="default: map.mbtiles")
    return parser.parse_args(argv)


def make(args):
    started = time.time()
    if not args.output.endswith(".mbtiles"):
        raise Problem("The name after -o must end with .mbtiles")
    found = re.fullmatch(r"(\d+)(?:-(\d+))?", args.zooms)
    low, high = (int(found[1]), int(found[2] or found[1])) if found else (0, 0)
    if not 13 <= low <= high <= 16:
        raise Problem("--zooms: between 13 and 16, for example 13-16")
    if not (0 < args.radius <= 200 and 0 < args.margin <= 50):
        raise Problem("--radius: up to 200 km, --margin: up to 50 km")
    if args.osm_file:
        args.source = "osm"
        if not Path(args.osm_file).is_file():
            raise Problem(f"{args.osm_file}: file not found")
    source = "from" if args.file else args.source
    double = source == "ign" if args.double is None else args.double and source != "osm"
    where, osm, given = area(args), None, None

    if args.file:
        given = TileFile(args.file)
        wanted = {}
        for zoom in range(low, high + 1):
            tiles = given.tiles(zoom - double)
            if double:
                tiles = {(2 * x + i, 2 * y + j) for x, y in tiles for i in (0, 1) for j in (0, 1)}
            tiles = tiles & where(zoom) if where else tiles
            if tiles:
                wanted[zoom] = tiles
        if not wanted:
            raise Problem(f"{args.file}: nothing at zooms {args.zooms} in this area (it has {sorted(given.zooms)})")
    else:
        if args.osm_file:
            osm = Osm()
            osm.read(args.osm_file)
            if not osm.nodes:
                raise Problem(f"{args.osm_file}: no OpenStreetMap data in this file")
            if not where:
                with open(args.osm_file, encoding="utf-8") as file:
                    box = re.search(r"<bounds ([^>]*)>", file.read(2000))
                edges = dict(re.findall(r'(\w+)="([-\d.]+)"', box[1])) if box else {}
                if len(edges) < 4:
                    raise Problem(f"{args.osm_file}: no <bounds> in this file, add --bbox or --around")
                rectangle = [float(edges[k]) for k in ("minlon", "minlat", "maxlon", "maxlat")]
                where = lambda zoom: tiles_in_box(rectangle, zoom)  # noqa: E731
        if not where:
            raise Problem("Which area? Add --around LAT,LON, --route FILE.gpx or --bbox W,S,E,N (--help for more)")
        wanted = {zoom: where(zoom) for zoom in range(low, high + 1)}

    total = sum(map(len, wanted.values()))
    size = total * TILE_BYTES[source]
    west, south, east, north = bounds(wanted[max(wanted)], max(wanted))
    counts = ", ".join(f"zoom {z}: {len(t)}" for z, t in wanted.items())
    print(
        f"Area: {south:.3f},{west:.3f} to {north:.3f},{east:.3f}\n{total} tiles ({counts}), about {size / 1e6:.0f} MB",
        flush=True,
    )
    if size > 4e9:
        raise Problem("The SD card (FAT32) does not accept a file over 4 GB: make several smaller maps")

    work = Work(f"{args.output}.work")
    region = tiles_at(wanted, 13)
    credits = []
    if source == "osm":
        if not osm:
            osm = overpass(work, "OpenStreetMap data", MAP_QUERY, region)
        credits.append(CREDIT_OSM)
        if not args.no_contours:
            credits.append(CREDIT_ELEVATION)
        job = OsmJob(osm, wanted, work, not args.no_contours)
    else:
        prefix = "ign" if source == "ign" else f"{Path(args.file).absolute()} {os.path.getmtime(args.file)}"
        job = RasterJob(work.path, prefix, wanted, 2 if double else 1, source == "ign")
        needed = {}
        for zoom in wanted:
            tiles, z = job.sources(zoom)
            needed |= {f"{prefix}/{z}/{x}/{y}": (z, x, y) for x, y in tiles}
        if source == "ign":
            work.download("Download", {k: IGN_URL.format(z=z, x=x, y=y) for k, (z, x, y) in needed.items()})
            credits.append(CREDIT_IGN)
        else:
            for key, (z, x, y) in needed.items():
                work.put(key, given.read(z, x, y) or b"")
            work.db.commit()
            credits.append(re.sub(r"<[^>]*>", "", given.credit))

    places = []
    if not args.no_places:
        try:
            if not osm:
                osm = overpass(work, "Huts and water of OpenStreetMap", PLACE_QUERY, region)
            places = merge_places(osm, refuges_info(work, region), region)
            credits += [c for c in (CREDIT_OSM, CREDIT_REFUGES) if c not in credits]
        except Problem as error:
            print(f"No list of huts: {error}", file=sys.stderr)

    out = MapFile(args.output)
    draw(job, job.blocks(), out.add, total)
    if not out.count:
        out.part.unlink()
        raise Problem("Nothing to draw here. The IGN map covers France only: try --source osm")
    if out.count < total:
        print(f"{total - out.count} tiles are missing: no map there. IGN covers France only.", file=sys.stderr)
    info = {
        "name": args.name or Path(args.output).stem,
        "format": "png",
        "type": "baselayer",
        "version": "1.0",
        "description": "Grays for a 235 dpi e-paper screen, made by make_map.py",
        "attribution": ", ".join(c for c in credits if c),
        "bounds": f"{west:.6f},{south:.6f},{east:.6f},{north:.6f}",
        "center": f"{(west + east) / 2:.6f},{(south + north) / 2:.6f},{min(wanted) + 1}",
        "minzoom": str(min(wanted)),
        "maxzoom": str(max(wanted)),
    }
    out.finish(info, places)
    work.close(args.keep_downloads)
    if args.preview:
        preview(args.output, args.preview)
    megabytes = os.path.getsize(args.output) / 1e6
    print(f"{args.output}: {megabytes:.1f} MB, {out.count} tiles, {len(places)} huts, shelters and water points, "
          f"{time.time() - started:.0f} s. Copy it into /maps on the SD card.")  # fmt: skip


def main(argv=None):
    try:
        make(arguments(argv))
    except Problem as error:
        sys.exit(f"Error: {error}")
    except OSError as error:  # disk full, folder not writable…
        sys.exit(f"Error: {error}")
    except sqlite3.Error as error:
        sys.exit(f"Error: damaged file or full disk ({error}). Delete the .work file and try again.")
    except KeyboardInterrupt:
        sys.exit("\nStopped. Run the same command again to continue.")


if __name__ == "__main__":
    main()
