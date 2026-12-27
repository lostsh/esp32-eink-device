// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// A monkey uses all the apps while everything goes wrong around it: card removed or full, damaged files, packets,
// crashes. The GPS service, the hike, the maps, the articles and the mesh node are the real ones.
//   MONKEY="steps seed" .pio/build/sim/program   for a long run
#include <lvgl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <random>
#include <string>
#include <vector>

#include "apps/apps.h"
#include "core/app_manager.h"
#include "gps_board.h"
#include "gps_test.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "hal/storage.h"
#include "hike/service.h"
#include "mesh/service.h"
#include "mesh_sim.h"
#include "power_sim.h"
#include "sim.h"
#include "storage_sim.h"

using gps::Recording;

namespace {

std::mt19937 rng;
int below(int n) { return rng() % n; }
bool chance(int percent) { return below(100) < percent; }

char doing[200] = "";
double slowest = 0;
std::string slowestDoing;

int64_t clockError = 0;  // set by hand to another day, until the next time the monkey does something
void setClock() {
  const time_t t = gpsBoard.utc + clockError;
  localtime_r(&t, &powerSim.clock);
}

// One pass of loop(), which nothing may block for long.
void loopOnce(int ms) {
  lv_tick_inc(ms);
  const auto start = std::chrono::steady_clock::now();
  gps_board::update();
  app_manager::update();
  hike::update(lv_tick_get());
  messaging::unread();  // the radio
  const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  if (took > slowest) {
    slowest = took;
    slowestDoing = doing;
  }
}

double heading = 0, speed = 4 / 3.6;
void pass(int seconds) {
  Walker &w = gpsBoard.walker;
  while (seconds-- > 0) {
    if (chance(2)) heading += (below(200) - 100) / 100.0;
    if (chance(1)) speed = chance(30) ? 0 : (2 + below(4)) / 3.6;
    w.heading = heading;
    w.speed = speed;
    w.east += speed * sin(heading);
    w.north += speed * cos(heading);
    gpsBoard.second();
    setClock();
    for (int i = 0; i < 4; i++) loopOnce(250);
  }
}
void settle(int ms) {
  for (int t = 0; t < ms; t += 10) loopOnce(10);
}
void press(int x, int y, int hold = 50) {
  touch(true, x, y);
  settle(hold);
  touch(false, x, y);
  settle(80);
}

void write(const std::string &path, const std::string &data) {
  if (FILE *f = fopen(("sim/sd" + path).c_str(), "wb")) {
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
  }
}
std::string read(const std::string &path) {
  std::string s;
  if (FILE *f = fopen(("sim/sd" + path).c_str(), "rb")) {
    char block[4096];
    for (size_t n; (n = fread(block, 1, sizeof block, f)) > 0;) s.append(block, n);
    fclose(f);
  }
  return s;
}

// Names and texts as a hostile or broken program would write them.
std::string nasty() {
  static const char *const kPieces[] = {
      "%s%n%d", "\xFF\xFE", "\xC3", "\xE2\x82", "\xF0\x9F\x98\x80", "\n",         "\t", "\x01\x1B[2J", "&amp;", "]]>",
      "<name>", "../..",    "é",    "a",        "\xED\xA0\x80",     "#FF0000 x#", " "};
  std::string s;
  for (int i = below(chance(5) ? 2000 : 12); i >= 0; i--) s += kPieces[below(sizeof kPieces / sizeof *kPieces)];
  return s;
}

constexpr const char *kMaps[] = {
    "/maps/valley.mbtiles",       "/maps/damaged.mbtiles",         "/maps/monkey.mbtiles",
    "/map_test/names.mbtiles",    "/map_test/normal.mbtiles",      "/map_test/view.mbtiles",
    "/map_test/bomb.mbtiles",     "/map_test/exponential.mbtiles", "/map_test/text_tile.mbtiles",
    "/map_test/circular.mbtiles", "/map_test/deep_exists.mbtiles"};
constexpr const char *kRoutes[] = {"/routes/lake.gpx", "/routes/far.gpx", "/routes/broken.gpx", "/routes/monkey.gpx"};
constexpr const char *kStates[] = {"/cache/hike.txt", "/cache/reader.txt", "/cache/articles"};

void damage(std::string &s) {
  for (int i = below(20); i >= 0 && !s.empty(); i--) {
    const size_t at = rng() % s.size();
    switch (below(5)) {
      case 0:
        s[at] = static_cast<char>(rng());
        break;
      case 1:
        s.erase(at, rng() % 600);
        break;
      case 2:
        s.insert(at, nasty());
        break;
      case 3:
        s[at] ^= 1 << below(8);
        break;
      default:
        if (chance(10)) s.resize(at);
    }
  }
}

// --- What must never happen to a recording ---

struct Problems {
  int resumed = 0, restarts = 0, tracks = 0;
  bool ok = true;
  void fail(const char *what) {
    ok = false;
    const gps::Track t = gps::status().track;
    printf("       %s: %s (now %d, %s, %u points)\n", doing, what, static_cast<int>(t.state), t.file.c_str(), t.points);
  }
} problems;

int quick = 0;      // restarts in a row
bool idle = false;  // no recording after the last restart
int64_t restartedAt = 0;

void restart(bool wanted, int away) {
  const gps::Track before = gps::status().track;
  const bool card = !storage::sim::failing && storage::sim::sectorsLeft < 0;
  storage::sim::sectorsLeft = -1;
  if (!wanted) storage::sim::failing = true;  // the app that is open has no time to save anything
  const std::string file = before.file;
  touch(false, 0, 0);
  if (!wanted) {
    app_manager::goHome();
    app_manager::update();
  }
  storage::sim::failing = wanted && !card;
  clockError = mktime(&powerSim.clock) - gpsBoard.utc;  // a restart does not correct the clock
  gpsBoard.reboot(away, wanted);
  if (wanted) {
    app_manager::goHome();
    app_manager::update();
  }
  storage::sim::failing = false;
  setClock();
  hike::begin();
  problems.restarts++;
  if (wanted) quick = 0;
  if (gpsBoard.utc - restartedAt > 130 + away) quick = 0;
  if (idle && before.state != Recording::Idle) quick = 0;  // started by hand since
  if (!wanted) quick++;
  restartedAt = gpsBoard.utc;
  const int points = file.empty() ? 0 : trackPoints(file);
  if (points < 0) problems.fail("track damaged by a restart");
  const bool late = chance(20);  // the card is only there after a while
  storage::sim::failing = late;
  pass(late ? 25 : 2);
  storage::sim::failing = false;
  pass(late ? 12 : 1);
  clockError = 0;
  const gps::Track after = gps::status().track;
  idle = after.state == Recording::Idle;
  if (quick > 3) return;  // given up, see test_gps_board.cpp
  // Paused before its first point: there is nothing to go on with.
  if (before.state == Recording::Paused && file.empty() && after.state == Recording::Idle) return;
  if (after.state != before.state) problems.fail(format("restart: was %d", static_cast<int>(before.state)).c_str());
  if (before.state == Recording::Idle || before.error || !card) return;
  const bool same = before.state == Recording::Paused || away < 7000;
  if (same && !file.empty() && (after.file != file || static_cast<int>(after.points) < points))
    problems.fail("restart: not the same track");
  problems.resumed += same && !file.empty();
}

// --- The monkey ---

struct Monkey {
  Device friendly{"Bob"};
  Relay relay;
  std::string maps[3], routes[4];

  Monkey() {
    for (int i = 0; i < 2; i++) maps[i] = read(kMaps[i]);
    for (int i = 0; i < 3; i++) routes[i] = read(kRoutes[i]);
    maps[2] = maps[0];
    routes[3] = routes[0];
  }
  ~Monkey() {
    for (int i = 0; i < 2; i++) write(kMaps[i], maps[i]);
    for (int i = 0; i < 3; i++) write(kRoutes[i], routes[i]);
    unlink("sim/sd/maps/monkey.mbtiles");
    unlink("sim/sd/routes/monkey.gpx");
  }

  void touchSomewhere() {
    static constexpr lv_point_t kSpots[] = {{45, 130},  {45, 40},   {140, 826}, {400, 826}, {67, 918},  {202, 918},
                                            {337, 918}, {472, 918}, {490, 524}, {490, 436}, {490, 348}, {270, 120},
                                            {270, 878}, {140, 700}, {400, 700}, {140, 300}, {400, 300}, {494, 818},
                                            {494, 134}, {486, 906}, {270, 722}, {270, 822}, {270, 634}, {140, 914}};
    const lv_point_t p = chance(50)
                             ? kSpots[below(sizeof kSpots / sizeof *kSpots)]
                             : lv_point_t{static_cast<lv_coord_t>(below(540)), static_cast<lv_coord_t>(below(960))};
    snprintf(doing, sizeof doing, "touch %d,%d", p.x, p.y);
    press(p.x, p.y, chance(5) ? 900 : 50);
  }

  void drag() {
    int x = below(540), y = below(960);
    snprintf(doing, sizeof doing, "drag from %d,%d", x, y);
    for (int i = below(12); i >= 0; i--) {
      touch(true, x, y);
      settle(30);
      x = std::min(539, std::max(0, x + below(200) - 100));
      y = std::min(959, std::max(0, y + below(200) - 100));
    }
    if (chance(10)) homeFlag = true;  // with the finger down
    settle(30);
    touch(false, x, y);
    settle(80);
  }

  void button() {
    snprintf(doing, sizeof doing, "button");
    (chance(60) ? homeFlag : chance(50) ? sideFlag : powerSim.homeHeld) = true;
    settle(50);
  }

  void packet() {
    snprintf(doing, sizeof doing, "packet");
    switch (below(4)) {
      case 0: {
        std::string s;
        for (int i = below(255); i >= 0; i--) s += static_cast<char>(rng());
        if (chance(50) && !friendly.lastSent.empty()) {
          s = friendly.lastSent;
          s[rng() % s.size()] ^= 1 << below(8);
        }
        me().inbox.push(s);
        break;
      }
      case 1:
        if (mesh::Packet *p =
                relay.advert(nasty().substr(0, 31).c_str(), 1 + below(4), below(180) - 90, below(360) - 180))
          relay.mesh().sendFlood(p);
        break;
      case 2:
        for (const messaging::Conversation &c : friendly.node.conversations())
          friendly.node.send(c.id, nasty().substr(0, 100).c_str());
        break;
      default:
        friendly.node.announce();
    }
  }

  void card() {
    using namespace storage::sim;
    snprintf(doing, sizeof doing, "card");
    freeBytes = chance(20) ? below(40000) : UINT32_MAX;
    failing = chance(25);
    if (chance(20)) pass(below(200));
    failing = false;
  }

  void files() {
    const int which = below(4);
    snprintf(doing, sizeof doing, "file %d", which);
    if (which == 0) {
      std::string s = maps[0];
      if (chance(70)) damage(s);
      write(kMaps[2], s);
      if (chance(10)) unlink("sim/sd/maps/monkey.mbtiles");
    } else if (which == 1) {
      std::string s = routes[0];
      s.replace(s.find("Tour of the lake"), 16, nasty());
      if (chance(70)) damage(s);
      write(kRoutes[3], s);
      if (chance(10)) unlink("sim/sd/routes/monkey.gpx");
    } else if (which == 2) {
      const char *state = kStates[below(2)];
      std::string s = read(state);
      damage(s);
      write(state, s);
    } else {
      std::vector<storage::Entry> entries;
      storage::list("/cache/articles", entries);
      if (entries.empty()) return;
      const std::string path = "/cache/articles/" + entries[rng() % entries.size()].name;
      std::string s = read(path);
      damage(s);
      write(path, s);
    }
  }

  void record() {
    const int what = below(8);
    snprintf(doing, sizeof doing, "record %d", what);
    if (what < 3) gps::start();
    if (what == 3) gps::pause();
    if (what == 4) gps::resume();
    if (what == 5 && chance(30)) gps::stop();
    if (what == 6) gps::setInterval(gps::kIntervals[below(5)]);
    if (what == 7) {
      if (chance(50)) hike::setMap(kMaps[below(chance(60) ? 3 : 11)]);
      if (chance(50)) hike::follow(kRoutes[below(4)]);
    }
    settle(20);
  }

  void step() {
    const int dice = below(1000);
    if (dice < 480) return touchSomewhere();
    if (dice < 530) return drag();
    if (dice < 600) return button();
    if (dice < 680) return packet();
    if (dice < 700) return card();
    if (dice < 750) return files();
    if (dice < 800) return record();
    if (dice < 820) {
      snprintf(doing, sizeof doing, "sync");
      finishSync(chance(60) ? "" : "Cannot connect to Wi-Fi");
      return settle(50);
    }
    if (dice < 835) {
      snprintf(doing, sizeof doing, "sky");
      gpsBoard.sky = chance(80);
      gpsBoard.mute = chance(10);
      powerSim.clockValid = chance(90);
      powerSim.sleepsAlone = chance(50);
      return;
    }
    if (dice < 845) {
      snprintf(doing, sizeof doing, "restart");
      return restart(chance(30), chance(90) ? 3 + below(20) : 3600 * (1 + below(12)));
    }
    if (dice < 850) {
      snprintf(doing, sizeof doing, "power cut while writing");
      storage::sim::sectorsLeft = below(60);
      pass(below(100));
      return restart(false, 5);
    }
    if (dice < 860) {
      snprintf(doing, sizeof doing, "long wait");
      return pass(chance(20) ? 1800 : 150);
    }
    snprintf(doing, sizeof doing, "wait");
    pass(1 + below(8));
  }
};

void stuck(int) {
  printf("FAILED  stability: blocked in \"%s\"\n", doing);
  abort();
}

void testMonkey(int steps, int seed) {
  rng.seed(seed);
  problems = {};
  slowest = 0;
  gpsBoard.walker = {};
  signal(SIGALRM, stuck);
  const int drawn = refreshes;
  const int64_t begun = gpsBoard.utc;
  {
    Monkey monkey;
    for (int i = 0; i < steps; i++) {
      alarm(120);
      monkey.step();
      if (getenv("MONKEY") && i % 1000 == 0) {
        printf("%d: %ld blocks, %d refreshes, %lld h, %d restarts, slowest %.0f ms (%s)\n", i, liveBlocks,
               refreshes - drawn, static_cast<long long>(gpsBoard.utc - begun) / 3600, problems.restarts, slowest,
               slowestDoing.c_str());
        system("find sim/sd/tracks -name '*.gpx' -mmin +2 -delete");
      }
      if (i % 50) continue;
      const gps::Track t = gps::status().track;
      if (!t.file.empty() && access(("sim/sd" + t.file).c_str(), F_OK) == 0) {
        problems.tracks++;
        if (trackPoints(t.file) < 0) problems.fail("track not valid");
      }
    }
    alarm(0);
    storage::sim::failing = false;
    storage::sim::freeBytes = UINT32_MAX;
    storage::sim::sectorsLeft = -1;
  }
  printf("       %d gestures and troubles in %lld h: %d restarts, %d recordings resumed, slowest step %.0f ms (%s)\n",
         steps, static_cast<long long>(gpsBoard.utc - begun) / 3600, problems.restarts, problems.resumed, slowest,
         slowestDoing.c_str());
  check(problems.ok, "stability: every recording goes on after a restart, no track damaged");
}

// --- Two days ---

// Along the route, lap after lap, with a map, a recording and messages; millis() starts again from 0 on the way.
void testDays(int hours) {
  slowest = 0;
  hike::setMap("/maps/valley.mbtiles");
  hike::follow("/routes/lake.gpx");
  settle(1000);
  const std::vector<hike::LinePoint> line = hike::line();
  Device friendly("Bob");
  gpsBoard.walker = {};
  gpsBoard.sky = true;
  gpsBoard.mute = false;
  gps::setInterval(0);
  gps::start();
  app_manager::open(apps::gps);
  Walker &w = gpsBoard.walker;
  size_t next = 1;
  long most = 0;
  int drawn = 0, busiest = 0;
  uint32_t lastTick = lv_tick_get();
  bool wrapped = false, right = true;
  const int64_t begun = gpsBoard.utc;
  const long atHome = liveBlocks;
  for (int hour = 0; hour < hours; hour++) {
    if (hour % 5 == 4) app_manager::goHome();
    if (hour % 5 == 0) app_manager::open(apps::gps);
    if (hour % 12 == 7) gps::setInterval(5);
    if (hour % 12 == 9) gps::setInterval(0);
    drawn = refreshes;
    for (int second = 0; second < 3600; second++) {
      double left = 1.1;
      while (left > 0) {
        const double east =
                         (line[next].longitude - gpsBoard.module.longitude0) * gpsBoard.module.eastPerDegree - w.east,
                     north = (line[next].latitude - gpsBoard.module.latitude0) * 111143 - w.north;
        const double away = hypot(east, north), step = std::min(left, away);
        if (away > 0) {
          w.heading = atan2(east, north);
          w.east += east / away * step;
          w.north += north / away * step;
        }
        left -= step;
        if (step == away) next = next + 1 < line.size() ? next + 1 : 1;
      }
      w.speed = 1.1;
      gpsBoard.second();
      setClock();
      for (int i = 0; i < 4; i++) loopOnce(250);
      if (second % 1200 == 0)
        for (const messaging::Conversation &c : friendly.node.conversations()) friendly.node.send(c.id, "ok ?");
      wrapped |= lv_tick_get() < lastTick;
      lastTick = lv_tick_get();
    }
    busiest = std::max(busiest, refreshes - drawn);
    const gps::Track t = gps::status().track;
    const hike::Guide g = hike::guide();
    right &= t.state == Recording::Active && !t.error && gps::status().fixAgeS < 400 && g.joined && !g.off &&
             llabs(static_cast<int64_t>(t.durationS) - (gpsBoard.utc - begun)) < 10;
    if (hour % 5 == 4) most = std::max(most, liveBlocks - atHome);
  }
  gps::stop();
  const gps::Track t = gps::status().track;
  printf("       %d h: %u points, %u km, %d refreshes in an hour at most, %+ld blocks, slowest step %.0f ms\n", hours,
         t.points, t.distanceM / 1000, busiest, most, slowest);
  check(right && wrapped && trackPoints(t.file) == static_cast<int>(t.points),
        "stability: long hike, millis() starting again from 0");
  check(busiest <= 90 && most < 60, "stability: long hike, bounded refreshes and memory");
  app_manager::goHome();
  settle(300);
}

// --- State files ---

// The power is cut after each sector in turn: the settings are the old ones or the new ones.
void testStateFiles() {
  bool ok = true;
  int cuts = 0;
  for (int limit = 0;; limit++) {
    hike::setMap("/maps/valley.mbtiles");
    hike::follow("/routes/lake.gpx");
    settle(200);
    storage::sim::sectorsLeft = limit;
    hike::setMap("/maps/other.mbtiles");
    hike::follow("/routes/far.gpx");
    hike::setMargin(90);
    settle(200);
    const bool cut = storage::sim::failing;
    storage::sim::failing = false;
    storage::sim::sectorsLeft = -1;
    hike::begin();
    settle(200);
    const std::string map = hike::mapFile(), route = hike::guide().file;
    ok &= (map == "/maps/valley.mbtiles" && route == "/routes/lake.gpx") ||
          (map == "/maps/other.mbtiles" && route == "/routes/far.gpx");
    ok &= hike::guide().route == hike::State::Ready;
    hike::setMargin(60);
    settle(20);
    if (!cut) break;
    cuts++;
  }
  check(ok && cuts >= 4, "stability: power cut while the hike is written, the old one or the new one");

  powerSim.unstable = true;
  hike::begin();
  const std::string kept = read("/cache/hike.txt");
  settle(200);
  check(hike::guide().route == hike::State::Failed && hike::mapFile().empty() && read("/cache/hike.txt") == kept,
        "stability: restarts in a row, neither the map nor the route is opened");
  powerSim.unstable = false;
  hike::follow("/routes/lake.gpx");
  settle(200);
  check(hike::guide().route == hike::State::Ready, "stability: and chosen again");
}

// --- Folders ---

void testFolders() {
  const auto name = [](int i) {
    return "sim/sd/routes/" + std::to_string(i) + "\xFF%s\xC3 " + std::string(i % 200, 'w') + ".gpx";
  };
  for (int i = 0; i < 5000; i++) fclose(fopen(name(i).c_str(), "w"));
  mkdir("sim/sd/routes/folder.gpx", 0755);
  hike::stopFollowing();
  hike::setMap("/map_test/names.mbtiles");
  const long blocks = liveBlocks;
  slowest = 0;
  app_manager::open(apps::gps);
  settle(300);
  long most = 0;
  for (const int row : {0, 1, 2, 3}) {  // routes, maps, huts, water
    press(400, 826);
    press(200, 226 + row * 100);
    most = std::max(most, liveBlocks - blocks);
    for (int i = 0; i < 6; i++) press(486, i < 4 ? 906 : 210);
    press(200, 250);  // the first one
    settle(1000);
    app_manager::goHome();
    settle(100);
    app_manager::open(apps::gps);
    settle(300);
    press(67, 918);
  }
  app_manager::goHome();
  settle(300);
  rmdir("sim/sd/routes/folder.gpx");
  for (int i = 0; i < 5000; i++) unlink(name(i).c_str());
  printf("       5000 files: %ld blocks in the list, slowest step %.0f ms\n", most, slowest);
  check(shows("Reader") && slowest < 1000, "stability: 5000 files and hostile names");
  hike::setMap("");
  hike::stopFollowing();
  settle(100);
}

// --- Recording ---

// A paused recording whose file is gone, then a new one: it must not come back paused.
void testPausedMark() {
  gpsBoard.sky = true;
  gps::setInterval(0);
  gps::start();
  pass(120);
  gps::pause();
  const std::string file = gps::status().track.file;
  rename(("sim/sd" + file).c_str(), "sim/sd/tracks/away");
  gpsBoard.reboot(5, false);
  gps::start();
  pass(120);
  gpsBoard.reboot(5, false);
  pass(5);
  check(!file.empty() && gps::status().track.state == Recording::Active && gps::status().track.file != file,
        "stability: a new recording after a paused one goes on after a crash");
  gps::stop();
  unlink("sim/sd/tracks/away");
}

}  // namespace

void testStability() {
  setenv("TZ", rtc::kTimezone, 1);
  tzset();
  powerSim.clockValid = true;
  setClock();
  const bool radio = hal::radioWanted();
  hal::setRadio(false);
  gpsBoard.begin();
  int steps = 3000, seed = 1;
  if (const char *more = getenv("MONKEY")) sscanf(more, "%d %d", &steps, &seed);
  gpsBoard.module.latitude0 = 45.924;
  gpsBoard.module.longitude0 = 6.869;
  gpsBoard.module.eastPerDegree = 77600;
  if (!getenv("MONKEY") || getenv("ALL")) {
    testPausedMark();
    testStateFiles();
    testFolders();
    // millis() starts again from 0 in three hours; the engine wants to be called at least every 25 days.
    while (static_cast<uint32_t>(-static_cast<int32_t>(lv_tick_get())) > 3 * 3600000u) {
      const uint32_t left = static_cast<uint32_t>(-static_cast<int32_t>(lv_tick_get())) - 3 * 3600000u + 1;
      loopOnce(std::min(left, 20u * 86400000));
    }
    testDays(getenv("DAYS") ? 48 : 5);
  }
  if (steps) testMonkey(steps, seed);
  gps::stop();
  gpsBoard.end();
  hal::setRadio(radio);
  powerSim.clockValid = false;
}
