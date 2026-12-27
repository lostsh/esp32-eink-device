#!/usr/bin/env python3
# Copyright (C) 2026 Yohann Vernhes
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the test maps of sim/map_test.cpp in sim/sd/map_test: valid, unusual and hostile. Called by make_books.py."""
import os
import random
import shutil
import sqlite3
import struct
import zlib

OUT = "sim/sd/map_test"
SIZE = 256
METADATA = "CREATE TABLE metadata (name TEXT, value TEXT);"
TILES = "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB);"
INDEX = "CREATE UNIQUE INDEX tile_index ON tiles (zoom_level, tile_column, tile_row);"
WEST, NORTH, COLUMNS, ROWS = 33218, 22590, 10, 10  # tiles of zoom 16, south of Paris


def level(zoom, x, y, px, py):
    """Same picture as level() in map_test.cpp: 0 to 15."""
    return (px // 16 + py // 16 + 3 * x + 5 * y + zoom) % 16


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def filtered(lines, pixel):
    """Applies the five filters in turn."""
    out, above = bytearray(), bytes(len(lines[0]))
    for number, line in enumerate(lines):
        kind = number % 5
        out.append(kind)
        for i, value in enumerate(line):
            a, b, c = (line[i - pixel] if i >= pixel else 0), above[i], (above[i - pixel] if i >= pixel else 0)
            p = a + b - c
            paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            out.append((value - [0, a, b, (a + b) // 2, paeth][kind]) & 255)
        above = line
    return bytes(out)


def png(zoom, x, y, kind="gray4", size=SIZE, interlaced=0, parts=1):
    rows = [[level(zoom, x, y, px, py) for px in range(size)] for py in range(size)]
    color, depth, pixel, extra = 0, 8, 1, b""
    if kind in ("gray1", "gray2", "gray4", "palette4"):
        depth = int(kind[-1])
        per = 8 // depth
        rows = [[sum((row[i + n] >> (4 - depth)) << (8 - depth * (n + 1)) for n in range(per))
                 for i in range(0, size, per)] for row in rows]
        if kind == "palette4":  # opaque grays, then black more and more transparent
            color = 3
            extra = (chunk(b"PLTE", b"".join(bytes([v * 17] * 3) for v in range(8)) + bytes(3 * 8))
                     + chunk(b"tRNS", bytes([255] * 8 + [255 - v * 17 for v in range(8, 16)])))
    elif kind == "gray8":
        rows = [[v * 17 for v in row] for row in rows]
    elif kind == "alpha":
        color, pixel = 4, 2
        rows = [[b for v in row for b in (0, 255 - v * 17)] for row in rows]
    elif kind == "rgb":
        color, pixel = 2, 3
        rows = [[b for v in row for b in (v * 17,) * 3] for row in rows]
    elif kind == "rgba":
        color, pixel = 6, 4
        rows = [[b for v in row for b in (0, 0, 0, 255 - v * 17)] for row in rows]
    data = zlib.compress(filtered([bytes(r) for r in rows], pixel), 9)
    step = len(data) // parts + 1
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, depth, color, 0, 0, interlaced))
            + extra + b"".join(chunk(b"IDAT", data[i:i + step]) for i in range(0, len(data), step))
            + chunk(b"IEND", b""))


KINDS = ["gray1", "gray2", "gray4", "palette4", "gray8", "alpha", "rgb", "rgba"]


def database(name, page=4096):
    db = sqlite3.connect(f"{OUT}/{name}.mbtiles")
    db.execute(f"PRAGMA page_size={page}")
    return db


def finish(db):
    db.commit()
    db.close()


def small(name, tiles, script=METADATA + TILES + INDEX, page=4096):
    """A few tiles only: list of (zoom, x, y, data)."""
    db = database(name, page)
    db.executescript(script)
    db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)", [(z, x, 2 ** z - 1 - y, d) for z, x, y, d in tiles])
    finish(db)


def area(zoom):
    shift = 16 - zoom
    for x in range(WEST >> shift, ((WEST + COLUMNS - 1) >> shift) + 1):
        for y in range(((NORTH + ROWS - 1) >> shift), (NORTH >> shift) - 1, -1):
            yield zoom, x, y


def views(count):
    """`tiles` is at the end of a chain of views."""
    sql = METADATA + TILES.replace("tiles", "v0", 1) + "CREATE UNIQUE INDEX i ON v0 (zoom_level, tile_column, tile_row);"
    for i in range(1, count + 1):
        sql += f"CREATE VIEW {'tiles' if i == count else f'v{i}'} AS SELECT * FROM v{i - 1};"
    return sql


def main():
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(OUT)
    metadata = [("name", "Forêt de Fontainebleau"), ("attribution", "© IGN"), ("format", "png"), ("minzoom", "3"),
                ("maxzoom", "99"), ("bounds", "2.472,48.4,2.53,48.44")]
    places = [("hut", "Refuge du Goûter", 45.851, 6.8303, 3835, "Open June to September \u2600"),
              ("water", "Source", 45.86, 6.83, None, None), ("shelter", "Abri Vallot", 45.8392, 6.8519, 4362, ""),
              ("castle", "Château " + "é" * 200, 45.8, 6.8, "x", "n" * 2000), (None, None, None, None, None, None),
              ("hut", "Nowhere", 1e300, "abc", 0, ""), ("hut", "Far", -45.0, -170.0, 10, "")]
    places += [("hut", f"Refuge {i}", 44 + i / 1000, 7.0, 1000 + i, "") for i in range(300)]

    db = database("normal")
    db.executescript(METADATA + TILES + INDEX + "CREATE TABLE places (kind TEXT, name TEXT, lat REAL, lon REAL, ele INTEGER, note TEXT);")
    db.executemany("INSERT INTO metadata VALUES (?, ?)", metadata)
    for zoom in range(13, 17):
        for z, x, y in area(zoom):
            if (z, x, y) == (16, WEST + 1, NORTH + 1):
                continue  # hole
            data = png(z, x, y, parts=1 + x % 3)
            db.execute("INSERT INTO tiles VALUES (?, ?, ?, ?)", (z, x, 2 ** z - 1 - y, data))
    db.executemany("INSERT INTO places VALUES (?, ?, ?, ?, ?, ?)", places)
    finish(db)

    # Size of the tiles of a real map, to count what is read from the card.
    noise = random.Random(1)
    rows = [bytes([0]) + bytes(noise.choice(b"\xff\xff\xee\x9f\xf8\x8f\xe7\x33\x00\xcc\xdd\xfe") for _ in range(SIZE // 2)) for _ in range(SIZE)]
    real = (png(4, 8, 5)[:33] + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))
    small("real", [(16, WEST + x, NORTH + y, real) for x in range(40) for y in range(39, -1, -1)])

    one = [(4, 8, 5, png(4, 8, 5))]
    small("formats", [(4, i, 5, png(4, i, 5, kind)) for i, kind in enumerate(KINDS)])
    small("page512", one, page=512)
    small("page65536", one, page=65536)
    small("wal", one)
    db = database("wal")
    db.execute("PRAGMA journal_mode=WAL")
    finish(db)

    # Names written by a broken or hostile program.
    junk = "CAST(? AS TEXT)"
    noise = [b"%s%n%d ", b"\xff\xfe", b"\xc3", b"\xe2\x82", b"\x01\x1b[2J", b"\n", b"\xed\xa0\x80", "é, © ".encode(), b"#FF0000 "]
    words = [b"".join(random.Random(i).choices(noise, k=20000 if i % 50 == 1 else i % 23)) for i in range(2000)]
    db = database("names")
    db.executescript(METADATA + TILES + INDEX + "CREATE TABLE places (kind TEXT, name TEXT, lat REAL, lon REAL, ele INTEGER, note TEXT);")
    db.executemany(f"INSERT INTO metadata VALUES (?, {junk})", [("name", words[1]), ("attribution", words[51])])
    db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)", [(z, x, 2 ** z - 1 - y, png(z, x, y)) for z, x, y in area(14)])
    db.executemany(f"INSERT INTO places VALUES (?, {junk}, ?, ?, ?, {junk})",
                   [("water" if i % 3 else "hut", word, 45 + i / 1000, 6 + i / 1000, i * 10 ** (i % 9), words[-i]) for i, word in enumerate(words)])
    finish(db)

    # Same picture stored once, as many tools do.
    db = database("view")
    db.executescript(METADATA + """CREATE TABLE map (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_id TEXT);
        CREATE TABLE images (tile_data BLOB, tile_id TEXT);
        CREATE UNIQUE INDEX map_index ON map (zoom_level, tile_column, tile_row);
        CREATE UNIQUE INDEX images_id ON images (tile_id);
        CREATE VIEW tiles AS SELECT map.zoom_level AS zoom_level, map.tile_column AS tile_column,
          map.tile_row AS tile_row, images.tile_data AS tile_data FROM map JOIN images ON images.tile_id = map.tile_id;""")
    db.execute("INSERT INTO images VALUES (?, 'a')", (png(4, 8, 5),))
    db.executemany("INSERT INTO map VALUES (4, ?, 10, 'a')", [(x,) for x in range(16)])
    finish(db)

    small("empty", [])
    small("no_index", [(9, x, y, os.urandom(3000)) for x in range(64) for y in range(64)], METADATA + TILES)
    small("jpeg", [(4, 8, 5, b"\xff\xd8\xff\xe0" + bytes(500))])
    small("vector", [(4, 8, 5, b"\x1f\x8b" + bytes(500))])
    small("interlaced", [(4, 8, 5, png(4, 8, 5, interlaced=1))])
    small("tiles512", [(4, 8, 5, png(4, 8, 5, "gray8", 512))])
    small("huge_tile", one + [(4, 9, 5, bytes(20_000_000))])
    # Announces a tile, then inflates to hundreds of megabytes.
    bomb = zlib.compress(bytes(200_000_000), 9)
    small("bomb", one + [(4, 9, 5, png(4, 9, 5)[:33] + chunk(b"IDAT", bomb))])
    small("no_metadata", one, TILES + INDEX)
    small("text_tile", one + [(4, 9, 5, "é" * 9), (4, 10, 5, None), (4, 11, 5, 3.5)])
    for count in (5, 60):
        db = database(f"views{count}")
        db.executescript(views(count))
        db.execute("INSERT INTO v0 VALUES (4, 8, 10, ?)", (png(4, 8, 5),))
        finish(db)

    # SQL of the file that never ends, or fills the memory.
    loop = "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n) SELECT "
    for name, select in (("endless", loop + "4 AS zoom_level, 8 AS tile_column, 10 AS tile_row, i AS tile_data FROM n WHERE i < 0"),
                         ("sorted", loop + "4 AS zoom_level, 8 AS tile_column, 10 AS tile_row, randomblob(1000) AS tile_data FROM n ORDER BY 4"),
                         ("blobs", "SELECT 4 AS zoom_level, 8 AS tile_column, 10 AS tile_row, zeroblob(2000000000) AS tile_data"),
                         ("circular", "SELECT * FROM tiles"),
                         ("exponential", "SELECT a.zoom_level, a.tile_column, a.tile_row, a.tile_data FROM "
                          + ", ".join(f"v AS {c}" for c in "abcdefgh"))):
        db = database(name)
        db.executescript(METADATA + TILES.replace("tiles", "t"))
        db.executemany("INSERT INTO t VALUES (4, ?, 5, 'x')", [(i,) for i in range(100)])
        if name == "exponential":
            db.execute("CREATE VIEW v AS " + " UNION ALL ".join(["SELECT * FROM t"] * 8))
        db.execute(f"CREATE VIEW tiles AS {select}")
        finish(db)

    # SQL as deep as possible, for the stack.
    columns = "zoom_level, tile_column, tile_row, tile_data"
    nested = "SELECT * FROM t"
    for _ in range(13):
        nested = f"SELECT * FROM ({nested} LIMIT 9)"
    scalar = "4"
    for _ in range(16):
        scalar = f"(SELECT {scalar} FROM t LIMIT 1)"
    deep = {"deep_unions": [f"CREATE VIEW {'tiles' if i == 5 else f'v{i}'} AS SELECT * FROM {f'v{i - 1}' if i > 1 else 't'}"
                            + " UNION SELECT * FROM t" * 7 for i in range(1, 6)],
            "deep_from": [f"CREATE VIEW tiles AS {nested}"],
            "deep_values": [f"CREATE VIEW tiles AS SELECT {scalar} AS zoom_level, 8 AS tile_column, 10 AS tile_row, "
                            "tile_data FROM t"],
            "deep_exists": ["CREATE VIEW v0 AS SELECT * FROM t"]
            + [f"CREATE VIEW {'tiles' if i == 4 else f'v{i}'} AS SELECT {columns} FROM t WHERE "
               + "EXISTS (SELECT 1 FROM t WHERE " * 9 + f"EXISTS (SELECT * FROM v{i - 1})" + ")" * 9 for i in range(1, 5)]}
    for name, sql in deep.items():
        db = database(name)
        db.executescript(METADATA + TILES.replace("tiles", "t") + "INSERT INTO t VALUES (4, 8, 10, 'x');" + ";".join(sql))
        finish(db)

    # Every page of a large table is read by a single instruction of SQLite.
    db = database("count")
    db.executescript(METADATA + """CREATE TABLE big (a BLOB);
        CREATE VIEW tiles AS SELECT 4 AS zoom_level, 8 AS tile_column, 10 AS tile_row, a AS tile_data
          FROM big WHERE (SELECT count(*) FROM big) < 0;""")
    db.executemany("INSERT INTO big VALUES (?)", [(bytes(3900),) for _ in range(3000)])
    finish(db)

    with open(f"{OUT}/text.mbtiles", "w") as f:
        f.write("not a map\n" * 1000)
    open(f"{OUT}/zero.mbtiles", "w").close()


if __name__ == "__main__":
    main()
