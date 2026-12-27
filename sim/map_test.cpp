// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Offline maps, with the files of make_maps.py.
#include "map_test.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <random>

#include "hal/eink_pixels.h"
#include "hal/storage.h"
#include "map/view.h"
#include "sim.h"
#include "storage_sim.h"

using namespace map;

static const char *kNormal = "/map_test/normal.mbtiles";
static constexpr int kWest = 33218, kNorth = 22590, kSide = 10;  // tiles of zoom 16 in normal.mbtiles
static const char *lastError = nullptr;

static std::string file(const char *name) { return std::string("/map_test/") + name + ".mbtiles"; }

static std::unique_ptr<Map> openFile(const char *name) { return open(file(name), &lastError); }

static bool refused(const char *name, const char *reason) {
  const bool ok = !openFile(name) && lastError && strstr(lastError, reason);
  if (!ok) printf("       %s: %s\n", name, lastError ? lastError : "opened");
  return ok;
}

// Same picture as level() in make_maps.py.
static int level(int zoom, int x, int y, int px, int py) { return (px / 16 + py / 16 + 3 * x + 5 * y + zoom) % 16; }

static bool exact(Map &map, int zoom, int x, int y, int depth = 4) {
  static uint8_t gray[kTile * kTile];
  if (!map.tile(zoom, x, y, gray)) return false;
  const int lost = 4 - depth, highest = (1 << depth) - 1;
  for (int i = 0; i < kTile * kTile; i++)
    if (gray[i] != (level(zoom, x, y, i % kTile, i / kTile) >> lost) * 255 / highest) return false;
  return true;
}

static void testFiles() {
  static uint8_t gray[kTile * kTile];
  {
    const auto map = open(kNormal, &lastError);
    check(map && map->info().attribution == "© IGN" && map->info().minZoom == 13 && map->info().maxZoom == 16 &&
              map->info().west == 2.472 && map->info().north == 48.44,
          "map: metadata, zooms from the tiles");
    if (!map) return;
    bool same = true;
    for (int zoom = 13; zoom <= 16; zoom++)
      for (int x = kWest >> (16 - zoom); x <= (kWest + kSide - 1) >> (16 - zoom); x++)
        for (int y = kNorth >> (16 - zoom); y <= (kNorth + kSide - 1) >> (16 - zoom); y++)
          if (zoom != 16 || x != kWest + 1 || y != kNorth + 1) same = same && exact(*map, zoom, x, y);
    check(same, "map: every pixel of every tile, all the filters");
    check(!map->tile(16, kWest + 1, kNorth + 1, gray) && !map->tile(12, 0, 0, gray) && !map->tile(17, 0, 0, gray) &&
              !map->tile(16, -1, 0, gray) && !map->tile(16, 65536, 0, gray) && !map->tile(40, 1, 1, gray),
          "map: tiles that are not in the file");

    const auto near = map->places(45.85, 6.83, 2, false);
    check(near.size() == 2 && near[0].name == "Refuge du Goûter" && near[0].kind == Kind::Hut &&
              near[0].altitudeM == 3835 && near[0].note == "Open June to September" && near[1].name == "Abri Vallot" &&
              near[1].kind == Kind::Shelter,
          "map: nearest places first, without the water between them");
    const auto water = map->places(45.85, 6.83, 1000, true);
    check(water.size() == 1 && water[0].name == "Source" && water[0].kind == Kind::Water && water[0].altitudeM == 0,
          "map: water points on their own");
    const auto all = map->places(45.8, 6.8, 1000, false);
    check(all.size() == 304 && all[0].kind == Kind::Other && all[0].name.size() <= 100 &&
              all[0].name.substr(0, 9) == "Château" + std::string(" ") && all[0].name.back() == '\xA9' &&
              all[0].note.size() == 500 && all.back().name == "Far" && map->places(45, 6, 0, false).empty(),
          "map: wrong positions left out, long texts cut between two letters");
  }
  {
    const auto map = openFile("formats");
    check(map && exact(*map, 4, 0, 5, 1) && exact(*map, 4, 1, 5, 2) && exact(*map, 4, 2, 5) && exact(*map, 4, 3, 5) &&
              exact(*map, 4, 4, 5) && exact(*map, 4, 5, 5) && exact(*map, 4, 6, 5) && exact(*map, 4, 7, 5),
          "map: PNG in gray of 1, 2, 4 and 8 bits, palette, RGB, with transparency");
  }
  for (const char *name :
       {"page512", "page65536", "wal", "view", "views5", "no_metadata", "bomb", "huge_tile", "text_tile"}) {
    const auto map = openFile(name);
    const std::string what = std::string("map: ") + name;
    check(map && exact(*map, 4, 8, 5) && map->places(0, 0, 5, false).empty() && !map->tile(4, 8, 0, gray),
          what.c_str());
    if (!map || what == "map: view") continue;
    for (int x = 9; x < 12; x++) check(!map->tile(4, x, 5, gray), "map: tile that is not a picture");
    check(exact(*map, 4, 8, 5), "map: still readable afterwards");
  }
  {
    const auto map = openFile("no_metadata");
    check(map && map->info().west == 0 && map->info().east == 22.5 && fabs(map->info().north - 55.7766) < 1e-3 &&
              fabs(map->info().south - 40.9799) < 1e-3,
          "map: bounds found without metadata");
  }
  check(refused("missing", "check the SD card") && refused("text", "damaged") && refused("zero", "not a map") &&
            refused("empty", "empty"),
        "map: missing or unrelated files");
  check(refused("jpeg", "not PNG") && refused("vector", "not PNG") && refused("interlaced", "not PNG") &&
            refused("tiles512", "256 x 256") && refused("no_index", "too slow") && refused("views60", "too complex"),
        "map: maps to prepare again");
  storage::write("/map_test/no_metadata.mbtiles-journal", "x");
  check(refused("no_metadata", "while it was being written"), "map: unfinished copy");
  storage::remove("/map_test/no_metadata.mbtiles-journal");
}

// SQL of the file: never more than the allowed work.
static void testHostile() {
  static uint8_t gray[kTile * kTile];
  for (const char *name : {"endless", "sorted", "blobs", "circular", "exponential", "count", "deep_unions", "deep_from",
                           "deep_values", "deep_exists"}) {
    storage::sim::readCalls = 0;
    const auto map = openFile(name);
    const bool drawn = map && map->tile(4, 8, 5, gray);
    printf("       %s: %s, %u reads\n", name, map ? "opened" : lastError, storage::sim::readCalls);
    check(!drawn && storage::sim::readCalls < 1000, "map: hostile view");
  }
}

// Every use of the map that the interface makes, on a file that may be anything.
static void useAll(const std::string &path) {
  static uint8_t gray[kTile * kTile];
  const auto map = open(path, &lastError);
  if (!map) return;
  for (int x = kWest - 1; x < kWest + kSide; x += 3)
    for (int y = kNorth - 1; y < kNorth + kSide; y += 3) map->tile(16, x, y, gray);
  for (const Place &p : map->places(45, 7, 20, false))
    if (p.name.size() > 100 || p.note.size() > 500) check(false, "map: text too long");
}

static void testDamaged() {
  std::string source;
  storage::read(kNormal, source, 1 << 20);
  const char *path = "/map_test/damaged.mbtiles";
  const long blocks = liveBlocks;
  std::mt19937 random(1);
  int opened = 0;
  for (int round = 0; round < 400; round++) {
    std::string bytes = source;
    if (round < 60) {
      bytes.resize(bytes.size() * round / 60);
    } else if (round < 90) {  // header: page size, version, reserved space, sizes, schema
      bytes[16 + round - 60] = random();
    } else {
      // Around the start of the pages, where their structure is, as often as in the contents.
      for (int n = 1 + random() % 30; n > 0; n--)
        bytes[random() % 2 ? random() % bytes.size() : random() % (bytes.size() / 4096) * 4096 + random() % 120] =
            random();
    }
    storage::write(path, bytes);
    useAll(path);
    opened += open(path, &lastError) != nullptr;
  }
  storage::remove(path);
  printf("       %d damaged files out of 400 opened\n", opened);
  check(liveBlocks == blocks, "map: 400 damaged files, no block lost");
}

static uint16_t pixel(const View &view, int x, int y) { return view.pixels()[y * view.width() + x]; }

// Compares the picture shown with what the tiles contain.
static bool rightPicture(const View &view, bool holes = true) {
  double latitude, longitude;
  view.toPosition({0, 0}, &latitude, &longitude);
  const Pixel corner = project(latitude, longitude, view.shownZoom());
  const int left = floor(corner.x), top = floor(corner.y), shift = 16 - view.shownZoom();
  for (int y = 0; y < view.height(); y += 3)
    for (int x = 0; x < view.width(); x += 3) {
      const int wx = left + x, wy = top + y, tx = wx / kTile, ty = wy / kTile;
      int gray = 15;
      if (tx == kWest + 1 && ty == kNorth + 1 && shift == 0) {
        if (!holes) continue;
        gray = level(15, tx / 2, ty / 2, wx / 2 % kTile, wy / 2 % kTile);
      } else if (tx >= kWest >> shift && tx <= (kWest + kSide - 1) >> shift && ty >= kNorth >> shift &&
                 ty <= (kNorth + kSide - 1) >> shift) {
        gray = level(view.shownZoom(), tx, ty, wx % kTile, wy % kTile);
      }
      lv_color_t color;
      color.full = pixel(view, x, y);
      if (display::gray4(color) != kPanelGrays[gray]) return false;
    }
  return true;
}

static int finish(View &view) {
  int steps = 1;
  while (!view.step() && steps < 100) steps++;
  return steps;
}

static void testView() {
  const auto map = open(kNormal, &lastError);
  if (!map) return;
  double latitude, longitude;
  unproject({(kWest + 4) * 256.0 + 100, (kNorth + 4) * 256.0 + 30}, 16, &latitude, &longitude);

  View view(*map, 540, 560);
  check(view.valid() && !view.busy() && !view.step() && pixel(view, 539, 559) == 0xFFFF, "view: white at first");
  view.show(latitude, longitude, 16);
  bool untouched = true;
  int steps = 0;
  while (!view.step()) {
    steps++;
    untouched = untouched && pixel(view, 270, 280) == 0xFFFF && view.empty();
  }
  check(untouched && steps == 9 && !view.busy() && !view.empty(), "view: one tile per step, then the whole picture");
  check(rightPicture(view), "view: every gray at its place");
  const Point centre = view.toScreen(latitude, longitude);
  const Point corner = view.toScreen(project(latitude, longitude, 0));
  check(centre.x == 270 && centre.y == 280 && corner.x == 270 && corner.y == 280, "view: position at the centre");
  double back = 0, side = 0;
  view.toPosition({270, 280}, &back, &side);
  check(fabs(back - latitude) < 3e-5 && fabs(side - longitude) < 3e-5, "view: from the screen to the position");

  view.move(180, 0);
  check(view.toScreen(latitude, longitude).x == 270, "view: coordinates of the picture shown until the next one");
  const int moved = finish(view);
  check(moved <= 5 && view.toScreen(latitude, longitude).x == 90 && rightPicture(view), "view: moving keeps the tiles");
  view.move(-180, 0);
  check(finish(view) == 1 && rightPicture(view), "view: back without reading the card");
  view.zoom(13);
  view.zoom(15);
  finish(view);
  check(view.zoom() == 15 && rightPicture(view), "view: zoom changed before the end");
  view.zoom(99);
  check(view.zoom() == 16, "view: limited to the zooms of the map");
  view.move(-700, -700);
  finish(view);
  check(rightPicture(view), "view: hole filled from the zoom below, white outside of the map");
  view.show(-40, -170, 14);
  finish(view);
  check(view.empty() && rightPicture(view), "view: nothing here");
  bool edges = true;
  for (const double lat : {90., -90., 89., 0.})
    for (const double lon : {-180., 180., 0.}) {
      view.show(lat, lon, 13);
      finish(view);
      view.move(-100000000, 100000000);
      finish(view);
      edges = edges && view.empty();
    }
  check(edges, "view: edges of the world");

  // The card goes away in the middle, then comes back. These tiles are too large for the cache of SQLite.
  const auto real = openFile("real");
  if (!real) return check(false, "view: tiles of a real size");
  View other(*real, 540, 560);
  unproject({(kWest + 20) * 256.0, (kNorth + 20) * 256.0}, 16, &latitude, &longitude);
  other.show(latitude, longitude, 16);
  finish(other);
  const std::vector<uint16_t> whole(other.pixels(), other.pixels() + 540 * 560);
  const auto same = [&] { return std::equal(whole.begin(), whole.end(), other.pixels()); };
  other.move(0, 3000);
  for (int i = 0; i < 3; i++) other.step();
  storage::sim::failing = true;
  finish(other);
  check(!other.empty() && pixel(other, 539, 0) == 0xFFFF && !same(), "view: card removed in the middle");
  other.move(0, -3000);
  finish(other);
  check(same(), "view: the tiles already read do not need the card");
  other.move(2000, 2000);
  finish(other);
  check(other.empty(), "view: no card");
  storage::sim::failing = false;
  other.move(-2000, 1000);
  finish(other);
  other.show(latitude, longitude, 16);
  finish(other);
  check(same(), "view: card back");
}

static void testMemory() {
  const long before = liveBlocks;
  std::mt19937 random(2);
  long peak = 0;
  for (int i = 0; i < 20; i++) {
    const auto map = open(kNormal, &lastError);
    const auto second = openFile("formats");
    View view(*map, 540, 560);
    for (int n = 0; n < 30; n++) {
      const Info &info = map->info();
      view.show(info.south + (info.north - info.south) * (random() % 100) / 100,
                info.west + (info.east - info.west) * (random() % 100) / 100, 13 + random() % 4);
      finish(view);
      if (!rightPicture(view)) check(false, "view: wrong picture after many moves");
    }
    peak = std::max(peak, liveBlocks - before);
  }
  printf("       %ld blocks at most\n", peak);
  check(liveBlocks == before && peak < 60, "map: bounded memory, no block lost");
}

// What a screen costs on the board, with tiles of 15 KB.
static void testCost() {
  using namespace storage::sim;
  readSectors = readCalls = tableSectors = 0;
  const auto map = openFile("real");
  if (!map) return check(false, "map: tiles of a real size");
  printf("       opening: %u reads, %u KB\n", readCalls, readSectors / 2);
  View view(*map, 540, 560);
  readSectors = readCalls = tableSectors = 0;
  double latitude, longitude;
  unproject({(kWest + 20) * 256.0, (kNorth + 20) * 256.0}, 16, &latitude, &longitude);
  view.show(latitude, longitude, 16);
  const int tiles = finish(view) - 1;
  const double tileSize = readSectors * 512.0 / tiles;
  printf("       screen: %d tiles, %u reads, %u KB, %.0f KB per tile, %u sectors of allocation table\n", tiles,
         readCalls, readSectors / 2, tileSize / 1024, tableSectors);
  check(tiles >= 9 && tileSize < 24 * 1024, "map: little more is read than the tiles themselves");
}

void testMap() {
  testFiles();
  testHostile();
  testDamaged();
  testView();
  testMemory();
  testCost();
}
