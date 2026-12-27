# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline checks of make_map.py: uv run --with-requirements tools/make_map.py tools/test_make_map.py"""

import io
import json
import math
import os
import re
import sqlite3
import struct
import tempfile
import unittest
from pathlib import Path

import make_map
import numpy as np
from PIL import Image, ImageDraw

LAT, LON = 45.9, 6.9
FOREST, PATH = (160, 166, 153), (118, 95, 95)

OSM = f"""<osm version="0.6"><bounds minlat="45.89" minlon="6.89" maxlat="45.91" maxlon="6.91"/>
<node id="1" lat="45.895" lon="6.895"/><node id="2" lat="45.905" lon="6.905"/>
<node id="3" lat="{LAT}" lon="{LON}"><tag k="tourism" v="alpine_hut"/><tag k="name" v="Top Hut"/>
 <tag k="ele" v="2040"/><tag k="capacity" v="30"/><tag k="phone" v="+33 1 99 00 00 00"/></node>
<node id="4" lat="45.903" lon="6.897"><tag k="amenity" v="drinking_water"/></node>
<node id="5" lat="45.898" lon="6.905"><tag k="natural" v="peak"/><tag k="name" v="Mont &lt;Test&gt;"/></node>
<node id="6" lat="45.880" lon="6.880"/><node id="7" lat="45.880" lon="6.920"/>
<node id="8" lat="45.920" lon="6.920"/><node id="9" lat="45.920" lon="6.880"/>
<way id="1"><nd ref="1"/><nd ref="2"/><nd ref="99"/><tag k="highway" v="path"/></way>
<way id="2"><nd ref="6"/><nd ref="7"/><nd ref="8"/></way><way id="3"><nd ref="6"/><nd ref="9"/><nd ref="8"/></way>
<relation id="1"><member type="way" ref="2" role="outer"/><member type="way" ref="3" role="outer"/>
 <tag k="type" v="multipolygon"/><tag k="landuse" v="forest"/></relation></osm>"""

REFUGES = {"features": [
    {"geometry": {"coordinates": [LON + 0.0005, LAT]}, "properties": {
        "nom": "refuge du test", "type": {"id": 10}, "etat": {"id": "ouverture"}, "coord": {"alt": 2050},
        "places": {"valeur": 40}, "info_comp": {"eau": {"valeur": "Oui"}},
        "proprio": {"valeur": "Gardien (privé) : 06 39 98 00 01\nTél du refuge : +33 4 65 71 00 00"}}},
    {"geometry": {"coordinates": [LON, LAT]}, "properties": {
        "nom": "gone", "type": {"id": 7}, "etat": {"id": "detruit"}, "coord": {"alt": 1}}},
]}  # fmt: skip


def png_of(image):
    data = io.BytesIO()
    image.save(data, "PNG")
    return data.getvalue()


def forest_tile():
    """In the colours of Plan IGN: dark forest, a thin path and a white road."""
    image = Image.new("RGB", (256, 256), FOREST)
    draw = ImageDraw.Draw(image)
    draw.line((0, 60, 255, 60), PATH, 1)
    draw.line((0, 160, 255, 160), "white", 4)
    return png_of(image)


def slope_tile():
    """Elevation from 1000 to 1510 m."""
    height = np.tile(np.arange(256) * 2 + 1000 + 32768, (256, 1))
    return png_of(Image.fromarray(np.stack([height >> 8, height & 255, height * 0], -1).astype(np.uint8)))


class MakeMap(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.before = os.getcwd()
        self.addCleanup(os.chdir, self.before)
        os.chdir(folder.name)
        self.asked, self.stop_after = [], None
        original = make_map.Work.request
        self.addCleanup(setattr, make_map.Work, "request", original)
        make_map.Work.request = lambda work, url, data=None: self.answer(url)

    def answer(self, url):
        if self.stop_after is not None and len(self.asked) >= self.stop_after:
            raise KeyboardInterrupt
        self.asked.append(url)
        if "geopf" in url:
            return forest_tile()
        if "terrarium" in url:
            return slope_tile()
        return OSM.encode() if "overpass" in url else json.dumps(REFUGES).encode()

    def run_map(self, *args):
        make_map.make(make_map.arguments([*args, "-o", "out.mbtiles"]))
        db = sqlite3.connect("out.mbtiles")
        self.addCleanup(db.close)
        return db, dict(db.execute("SELECT * FROM metadata"))

    def tile(self, db, zoom, lat=LAT, lon=LON):
        x, y = (make_map.world(lat, lon) * 2**zoom).astype(int)
        query = "SELECT tile_data FROM tiles WHERE zoom_level = ? AND tile_column = ? AND tile_row = ?"
        row = db.execute(query, (zoom, int(x), 2**zoom - 1 - int(y))).fetchone()
        self.assertIsNotNone(row, f"no tile at zoom {zoom}")
        return row[0]

    def fails(self, words, *args):
        with self.assertRaisesRegex(make_map.Problem, words):
            self.run_map(*args)

    def test_ign(self):
        self.stop_after = 5
        args = "--around", f"{LAT},{LON}", "--radius", "1.5"
        with self.assertRaises(KeyboardInterrupt):
            self.run_map(*args)
        self.assertFalse(Path("out.mbtiles").exists())
        first, self.stop_after = set(self.asked), None
        db, info = self.run_map(*args)
        self.assertEqual(len(self.asked), len(set(self.asked)), "a tile was downloaded twice")
        self.assertGreater(len(self.asked), len(first))
        self.assertFalse(Path("out.mbtiles.work").exists())
        self.assertTrue(info["attribution"].startswith("© IGN"))
        self.assertEqual((info["minzoom"], info["maxzoom"], info["format"]), ("13", "16", "png"))

        data = self.tile(db, 16)
        self.assertEqual(struct.unpack(">IIBB", data[16:26]), (256, 256, 4, 0))  # gray, 4 bits
        gray = np.asarray(Image.open(io.BytesIO(data)).convert("L"))
        self.assertGreater(np.median(gray), 220, "the forest must stay light")
        self.assertLess(gray[:, 128].min(), 110, "the path or the outline of the road must be dark")

        places = db.execute("SELECT * FROM places ORDER BY kind").fetchall()
        self.assertEqual([p[0] for p in places], ["hut", "water"])  # the same hut in both sources: once
        self.assertEqual(places[0][1], "Refuge du test")
        self.assertEqual(places[0][4:], (2050, "Guarded in season, 40 places, water nearby, tel. +33 4 65 71 00 00"))

    def test_tone_keeps_paths_and_roads(self):
        gray = make_map.tone(Image.open(io.BytesIO(forest_tile())), 2, True)
        self.assertLess(gray[118:124, 256].min(), 100)  # path
        self.assertGreater(gray[320, 256], 250)  # white road…
        self.assertLess(gray[306:318, 256].min(), 100)  # …between dark edges
        self.assertGreater(gray[200, 256], 230)

    def test_osm(self):
        db, info = self.run_map("--bbox", "6.89,45.89,6.91,45.91", "--source", "osm")
        self.assertIn("OpenStreetMap", info["attribution"])
        gray = np.asarray(Image.open(io.BytesIO(self.tile(db, 14))).convert("L"))
        self.assertEqual(np.bincount(gray.ravel()).argmax(), 238)  # forest made of two ways
        self.assertLess(gray.min(), 20)  # path, names
        west, south, east, north = map(float, info["bounds"].split(","))
        self.assertTrue(west <= 6.89 and south <= 45.89 and east >= 6.91 and north >= 45.91)

    def test_osm_file(self):
        Path("area.osm").write_text(OSM)
        db, _ = self.run_map("--osm-file", "area.osm", "--no-contours", "--no-places", "--zooms", "15")
        self.tile(db, 15)
        self.assertEqual(self.asked, [])
        self.assertEqual(db.execute("SELECT count(*) FROM places").fetchone(), (0,))

    def test_route(self):
        points = "".join(f'<trkpt lat="{45.9 + i / 100}" lon="6.9"/>' for i in range(0, 11, 5))
        Path("a.gpx").write_text(f'<gpx xmlns="http://x"><trk><trkseg>{points}</trkseg></trk></gpx>')
        tiles = make_map.area(make_map.arguments(["--route", "a.gpx", "--margin", "1"]))(16)
        for i in range(11):  # no hole between far points
            self.assertIn(tuple((make_map.world(45.9 + i / 100, 6.9) * 2**16).astype(int).tolist()), tiles)
        side = make_map.WORLD_M * math.cos(math.radians(45.9)) / 2**16 / 1000
        self.assertLess(len(tiles) * side**2, 40)  # about 2 km wide and 13 km long
        Path("bad.gpx").write_text("<gpx><trk>")
        self.fails("not a readable GPX", "--route", "bad.gpx")
        Path("bad.gpx").write_text("<gpx></gpx>")
        self.fails("no track", "--route", "bad.gpx")

    def test_wrong_arguments(self):
        self.fails("LAT,LON", "--around", "45.9")
        self.fails("Which area")
        self.fails("between 13 and 16", "--around", "45,6", "--zooms", "9-20")
        self.fails("in this order", "--bbox", "7,45,6,46")

    def mbtiles(self, data, form="png"):
        x, y = (make_map.world(LAT, LON) * 2**14).astype(int)
        with sqlite3.connect("in.mbtiles") as db:
            db.execute("CREATE TABLE metadata (name TEXT, value TEXT)")
            db.execute("CREATE TABLE tiles (zoom_level INT, tile_column INT, tile_row INT, tile_data BLOB)")
            db.executemany("INSERT INTO metadata VALUES (?, ?)", [("format", form), ("attribution", "<b>Me</b>")])
            db.execute("INSERT INTO tiles VALUES (14, ?, ?, ?)", (int(x), int(2**14 - 1 - y), data))
        db.close()

    def test_from_mbtiles(self):
        self.mbtiles(forest_tile())
        db, info = self.run_map("--from", "in.mbtiles", "--no-places")
        self.assertEqual(info["attribution"], "Me")
        self.tile(db, 14)
        db, info = self.run_map("--from", "in.mbtiles", "--no-places", "--double")
        self.assertEqual(db.execute("SELECT count(*) FROM tiles WHERE zoom_level = 15").fetchone(), (4,))
        self.fails("nothing at zooms", "--from", "in.mbtiles", "--around", "10,10")

    def test_from_vector(self):
        self.mbtiles(b"\x1f\x8bvector", "pbf")
        self.fails("vector", "--from", "in.mbtiles")

    def geopackage(self, code, kind="tiles"):
        Path("in.gpkg").unlink(missing_ok=True)
        x, y = (make_map.world(LAT, LON) * 2**14).astype(int)
        span = make_map.WORLD_M / 2**14
        with sqlite3.connect("in.gpkg") as db:
            db.executescript("""
                CREATE TABLE gpkg_contents (table_name TEXT, data_type TEXT, srs_id INT);
                CREATE TABLE gpkg_spatial_ref_sys (srs_id INT, organization_coordsys_id INT);
                CREATE TABLE gpkg_tile_matrix_set (table_name TEXT, min_x REAL, max_y REAL);
                CREATE TABLE gpkg_tile_matrix (table_name TEXT, zoom_level INT, pixel_x_size REAL, tile_width INT);
                CREATE TABLE "my map" (zoom_level INT, tile_column INT, tile_row INT, tile_data BLOB);
            """)
            half = make_map.WORLD_M / 2
            db.execute("INSERT INTO gpkg_contents VALUES ('my map', ?, 1)", (kind,))
            db.execute("INSERT INTO gpkg_spatial_ref_sys VALUES (1, ?)", (code,))
            corner = (
                float(x * span - half - 2 * span),
                float(half - y * span + span),
            )  # does not start at the world corner
            db.execute("INSERT INTO gpkg_tile_matrix_set VALUES ('my map', ?, ?)", corner)
            db.execute("INSERT INTO gpkg_tile_matrix VALUES ('my map', 3, ?, 256)", (span / 256,))
            db.execute('INSERT INTO "my map" VALUES (3, 2, 1, ?)', (forest_tile(),))
        db.close()

    def test_from_geopackage(self):
        self.geopackage(3857)
        db, _ = self.run_map("--from", "in.gpkg", "--no-places")
        self.tile(db, 14)
        self.geopackage(2154)
        self.fails("Lambert 93", "--from", "in.gpkg")
        self.geopackage(3857, "features")
        self.fails("vector", "--from", "in.gpkg")

    def test_from_pmtiles(self):
        from pmtiles.tile import Compression, TileType, zxy_to_tileid
        from pmtiles.writer import Writer

        x, y = (make_map.world(LAT, LON) * 2**14).astype(int)
        with open("in.pmtiles", "wb") as file:
            writer = Writer(file)
            writer.write_tile(zxy_to_tileid(14, int(x), int(y)), forest_tile())
            header = {"tile_type": TileType.PNG, "tile_compression": Compression.NONE, "center_zoom": 14}
            header |= {f"{k}_e7": int(v * 1e7) for k, v in zip(
                ("min_lon", "min_lat", "max_lon", "max_lat", "center_lon", "center_lat"), (6.8, 45.8, 7, 46, 6.9, 45.9)
            )}  # fmt: skip
            writer.finalize(header, {})
        db, _ = self.run_map("--from", "in.pmtiles", "--no-places")
        self.tile(db, 14)

    def test_from_damaged(self):
        Path("in.mbtiles").write_bytes(b"SQLite format 3\0" + b"x" * 5000)
        self.fails("damaged", "--from", "in.mbtiles")
        Path("in.mbtiles").write_bytes(b"hello")
        self.fails("expected", "--from", "in.mbtiles")
        self.fails("not found", "--from", "nothing.mbtiles")

    def test_phone(self):
        self.assertEqual(make_map.phone_in("Gardien : 06 39 98 56 78\nTél refuge : 04 65 71 00 01"), "04 65 71 00 01")
        self.assertEqual(make_map.phone_in("privé : 06 39 98 56 78"), "")
        self.assertEqual(make_map.phone_in("SIRET 12345678901234"), "")

    def test_user_agent(self):
        self.assertTrue(re.fullmatch(r"make_map\.py/[\d.]+ \([a-z ]+\)", make_map.USER_AGENT))


if __name__ == "__main__":
    unittest.main()
