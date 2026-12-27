// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// GPS engine: sentences of the L76K, hostile input, simulated walks compared with the truth, GPX files.
// GPS_KEEP=1 leaves the files in sim/sd/tracks, for an external XML or schema check.
#include "gps_test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>
#include <functional>
#include <new>

#include "gps/engine.h"
#include "gps/gpx.h"
#include "gps/nmea.h"
#include "gps_module.h"
#include "hal/storage.h"
#include "sim.h"
#include "sim_mem.h"
#include "storage_sim.h"

using namespace gps;

// Board + module + walker, one second at a time.
struct Hike {
  Engine engine;
  Module module;
  Walker walker;
  uint32_t ms = 5000;
  int64_t utc = kChristmas;
  bool fix = true;
  double distance = 0, ascent = 0, descent = 0, moving = 0;  // truth

  explicit Hike(const Sky &sky = kOpen, uint32_t seed = 1, uint32_t bootMs = 5000) : module(sky, seed), ms(bootMs) {
    engine.powered(true, ms);
  }

  void second(bool on = true) {
    const std::string s = on ? module.burst(utc, walker, fix) : "";
    const uint32_t start = ms;
    for (size_t at = 0; at < s.size(); at += 97) {  // 9600 baud: about 100 ms
      ms = start + 100 + at;
      engine.feed(s.data() + at, std::min<size_t>(97, s.size() - at), ms);
    }
    ms = start + 1000;
    engine.tick(ms);
    utc++;
  }
  void stay(int seconds) {
    walker.speed = 0;
    while (seconds--) second();
  }
  // Trails are never straight: the heading wanders by about 15 degrees.
  void step(double heading, double kmh, double slope, double wander) {
    bend.step(module.rng);
    walker.heading = heading * M_PI / 180 + wander * bend.value;
    walker.speed = kmh / 3.6;
    walker.east += walker.speed * sin(walker.heading);
    walker.north += walker.speed * cos(walker.heading);
    walker.altitude += walker.speed * slope;
    distance += walker.speed;
    (slope > 0 ? ascent : descent) += walker.speed * fabs(slope);
    moving++;
  }
  void walk(double heading, double metres, double kmh = 4, double slope = 0, bool on = true) {
    for (double done = 0; done < metres; done += walker.speed) {
      step(heading, kmh, slope, 1);
      second(on);
    }
  }
  Drift bend{0.26, 20};
  Track track() const { return engine.status().track; }
  void start() {
    engine.start(ms);
    module.rng.discard(1);
  }
};

// ---------------------------------------------------------------- GPX

struct Gpx {
  bool valid = false;
  int segments = 0, points = 0;
  double metres = 0;
  std::string first, last;
};

// Strict reader of what the engine writes: XML nesting, order of the elements in the schema, increasing times.
static Gpx parse(const std::string &s) {
  Gpx out;
  std::vector<std::string> open;
  static const char *const kOrder[] = {"ele", "time", "sat", "hdop"};
  int order = -1;
  bool ended = false;
  double latitude = 0, longitude = 0;
  std::string text;
  for (size_t i = 0; i < s.size();) {
    if (s[i] != '<') {
      if (open.empty() && !isspace(static_cast<unsigned char>(s[i]))) return out;
      text += s[i++];
      continue;
    }
    if (s.compare(i, 2, "<?") == 0) {
      const size_t end = s.find("?>", i);
      if (end == std::string::npos || (s.compare(i, 5, "<?xml") == 0) != (i == 0)) return out;
      i = end + 2;
      continue;
    }
    const size_t end = s.find('>', i);
    if (end == std::string::npos) return out;
    const std::string tag = s.substr(i + 1, end - i - 1);
    i = end + 1;
    if (tag[0] == '/') {
      if (open.empty() || open.back() != tag.substr(1)) return out;
      if (tag == "/time" && open.size() > 1 && open[open.size() - 2] == "trkpt") {
        if (text.size() != 20 || text <= out.last) return out;
        if (out.first.empty()) out.first = text;
        out.last = text;
      }
      open.pop_back();
      ended = open.empty();
      continue;
    }
    if (ended) return out;
    const std::string name = tag.substr(0, tag.find(' ')), parent = open.empty() ? "" : open.back();
    static const char *const kParents[][2] = {{"gpx", ""},     {"metadata", "gpx"}, {"trk", "gpx"},
                                              {"name", "trk"}, {"trkseg", "trk"},   {"trkpt", "trkseg"}};
    bool known = parent == "trkpt" || (name == "time" && parent == "metadata");
    for (const auto &k : kParents) known |= name == k[0] && parent == k[1];
    if (!known) return out;
    if (name == "trkseg") out.segments++;
    if (name == "trkpt") {
      double a, b;
      if (sscanf(tag.c_str(), "trkpt lat=\"%lf\" lon=\"%lf\"", &a, &b) != 2 || fabs(a) > 90 || fabs(b) > 180)
        return out;
      if (out.points++) out.metres += hypot((a - latitude) * 111143, (b - longitude) * 78475);
      latitude = a;
      longitude = b;
      order = -1;
    } else if (parent == "trkpt") {
      const int rank = std::find(kOrder, kOrder + 4, name) - kOrder;
      if (rank == 4 || rank <= order) return out;
      order = rank;
    }
    open.push_back(name);
    text.clear();
  }
  out.valid = ended;
  return out;
}

static std::string contents(const std::string &path) {
  std::string s;
  storage::read(path, s, 1 << 26);
  return s;
}
static Gpx gpx(const std::string &path) { return parse(contents(path)); }

int trackPoints(const std::string &path) {
  const Gpx g = gpx(path);
  return g.valid ? g.points : -1;
}

static std::vector<std::string> files() {
  std::vector<storage::Entry> entries;
  storage::list("/tracks", entries);
  std::vector<std::string> names;
  for (const auto &e : entries) names.push_back(e.name);
  return names;
}
static void clean() {
  storage::sim::failing = false;
  storage::sim::sectorsLeft = -1;
  storage::sim::freeBytes = UINT32_MAX;
  if (getenv("GPS_KEEP")) {
    static int n = 0;
    for (const std::string &name : files()) {
      mkdir("sim/sd/kept", 0755);
      rename(("sim/sd/tracks/" + name).c_str(), format("sim/sd/kept/%03d_%s", n++, name.c_str()).c_str());
    }
  }
  for (const std::string &name : files()) storage::remove("/tracks/" + name);
  remove("sim/sd/tracks");
}

// ---------------------------------------------------------------- Sentences and time

static const char *const kBurst[] = {"GNGGA,090500.000,4518.12345,N,00554.98765,E,1,14,0.9,1012.3,M,50.1,M,,",
                                     "GNGSA,A,3,05,12,15,18,24,25,29,,,,,,1.5,0.9,1.1,1",
                                     "GPGSV,2,1,07,05,43,190,31,12,28,240,38,15,51,300,41,18,63,050,44,0",
                                     "GPGSV,2,2,07,24,20,140,29,25,14,270,,29,33,090,35,0",
                                     "BDGSV,1,1,03,19,44,100,36,20,55,200,39,22,18,310,27,0",
                                     "GNRMC,090500.000,A,4518.12345,N,00554.98765,E,2.70,84.40,251226,,,A,V"};

static bool decode(const std::string &s, Epoch &e, size_t chunk = 1) {
  Decoder d;
  bool any = false;
  for (size_t i = 0; i < s.size(); i++) any |= d.push(s[i], i / chunk, e);
  return d.quiet(100000, e) || any;
}

static void testSentences() {
  std::string burst;
  for (const char *b : kBurst) burst += sentence(b);
  Epoch e;
  check(decode(burst, e) && e.valid && fabs(e.latitude - (45 + 18.12345 / 60)) < 1e-10 &&
            fabs(e.longitude - (5 + 54.98765 / 60)) < 1e-10 && e.used == 14 && e.fixType == 3 &&
            fabsf(e.altitudeM - 1012.3f) < 0.01f && fabsf(e.speedMs - 1.389f) < 0.001f && e.heard == 9 &&
            e.bestDb == 44 && e.day * 86400LL + e.timeOfDayMs / 1000 == kChristmas,
        "gps: burst of the L76K, all constellations together");
  const auto one = [&](const char *body) {
    e = Epoch();
    return decode(sentence(body), e) && e.valid;
  };
  check(one("GPGGA,120000,3351.5000,S,15112.6000,W,2,05,,,,,,,") && fabs(e.latitude + 33.8583333333) < 1e-9 &&
            fabs(e.longitude + 151.21) < 1e-9 && !e.hasAltitude,
        "gps: GGA alone, south and west, empty fields");
  check(one("GPRMC,120000.00,A,3351.5,N,15112.6,E,,,010127,,") && !e.hasSpeed && e.used == -1,
        "gps: RMC alone, no speed");
  bool refused = true;
  for (const char *bad :
       {"GPGGA,120000,9100.0,N,00500.0,E,1,05,1.0,10,M,,M,,", "GPGGA,120000,4560.0,N,00500.0,E,1,05,1.0,10,M,,M,,",
        "GPGGA,120000,4500.0,X,00500.0,E,1,05,1.0,10,M,,M,,", "GPGGA,120000,4500.0,N,18100.0,E,1,05,1.0,10,M,,M,,",
        "GPGGA,120000,4500.0,N,00500.0,E,6,05,1.0,10,M,,M,,", "GPGGA,120000,0000.0,N,00000.0,E,1,05,1.0,10,M,,M,,",
        "GPGGA,120000,,N,,E,1,05,1.0,10,M,,M,,", "GPGGA,120000,4e2,N,00500.0,E,1,05,1.0,10,M,,M,,",
        "GPGGA,120000,nan,N,00500.0,E,1,05,1.0,10,M,,M,,", "GPRMC,120000,V,4500.0,N,00500.0,E,1,1,010127,,,A",
        "GPRMC,120000,A,4500.0,N,00500.0,E,1,1,010127,,,E", "GPGGA,120000,4500.0,N", "GPGGA", ""})
    refused &= !one(bad);
  check(refused, "gps: out of range, estimated or incomplete positions refused");
  std::string wrong = sentence(kBurst[0]);
  wrong[20] ^= 1;
  std::string bare = std::string("$") + kBurst[0] + "\r\n";
  check(!decode(wrong, e) && !decode(bare, e) && !decode("$" + std::string(5000, 'A') + "\r\n", e),
        "gps: checksum required, endless line dropped");
  check(decode("$GPGGA,12\xFF" + burst.substr(0, 30) + burst, e) && e.valid,
        "gps: garbage and cut sentence before a good one");
  const long before = liveBlocks;
  Engine engine;
  const long afterNew = liveBlocks;
  engine.powered(true, 0);
  const long inUse = liveBlocks;
  for (int i = 0; i < 100; i++) engine.feed(burst.data(), burst.size(), i * 1000);
  check(liveBlocks == inUse && afterNew > before, "gps: no memory taken by the sentences");
}

static void testTime() {
  const auto first = [](int64_t utc, int seconds) {
    Hike h(kPerfect);
    h.utc = utc;
    h.stay(seconds);
    time_t t = 0;
    return h.engine.satelliteTime(h.ms, &t) ? static_cast<int64_t>(t) - h.utc : INT64_MIN;
  };
  check(first(kChristmas, 5) == INT64_MIN && llabs(first(kChristmas, 12)) <= 1,
        "gps: time given after ten seconds that agree");
  check(first(1167000000, 30) == INT64_MIN && first(kChristmas - 1024 * 604800LL, 30) == INT64_MIN &&
            first(2400000000LL, 30) == INT64_MIN,
        "gps: implausible dates refused (2006, 1024-week rollover, 2046)");
  check(llabs(first(1798761590, 30)) <= 1, "gps: time across New Year");

  Hike h(kPerfect, 1, UINT32_MAX - 20000);
  bool right = true;
  int known = 0;
  for (int i = 0; i < 60; i++) {
    h.second();
    time_t t;
    if (!h.engine.satelliteTime(h.ms + 500, &t)) continue;  // half a second later
    known++;
    right &= t == h.utc;
  }
  check(right && known >= 48, "gps: time right to the second while millis() wraps");
  h.fix = false;
  for (int i = 0; i < 1800; i++) h.second();
  time_t t = 0;
  check(h.engine.satelliteTime(h.ms + 500, &t) && t == h.utc && !h.engine.status().fix.valid &&
            h.engine.status().fixAgeS >= 1799 && h.engine.status().searchingS >= 1790,
        "gps: time kept without satellites, position marked as old");
  h.fix = true;
  h.utc += 18;  // the leap seconds have just been received
  h.stay(3);
  const bool doubt = !h.engine.satelliteTime(h.ms, &t);
  h.stay(10);
  check(doubt && h.engine.satelliteTime(h.ms + 500, &t) && t == h.utc, "gps: corrected time: doubt, then the new one");
  h.engine.powered(false, h.ms);
  check(!h.engine.satelliteTime(h.ms, &t), "gps: no time once powered off");

  // loop() blocked by the screen: the bytes of up to one second are read at once, always late.
  Hike late(kPerfect);
  std::mt19937 rng(3);
  double worst = 0;
  for (int i = 0; i < 600; i++) {
    const std::string s = late.module.burst(late.utc, late.walker);
    const uint32_t delay = rng() % 3 ? 100 : 100 + rng() % 850;
    late.engine.feed(s.data(), s.size(), late.ms + delay);
    late.engine.tick(late.ms + delay);
    if (i > 60) {
      for (int k = 0; k < 1000; k += 10) {  // when does the second change?
        late.engine.satelliteTime(late.ms + 950 + k, &t);
        if (t > late.utc) {
          worst = std::max(worst, k - 50.0);
          break;
        }
      }
    }
    late.ms += 1000;
    late.utc++;
  }
  printf("       satellite time: at most %.0f ms late, with sentences 100 to 950 ms late\n", worst);
  check(worst <= 150, "gps: delays of loop() do not move the time");
}

static void testHostile() {
  std::mt19937 rng(7);
  Hike h;
  h.start();
  h.walk(0, 100);
  std::string good;
  bool sane = true;
  for (int round = 0; round < 30000; round++) {
    std::string s = round % 10 ? h.module.burst(h.utc + rng() % 5, h.walker) : "";
    if (s.empty())
      for (int i = rng() % 300; i > 0; i--) s += static_cast<char>(rng());
    for (int k = rng() % 6; k > 0 && !s.empty(); k--) {
      const size_t at = rng() % s.size();
      switch (rng() % 5) {
        case 0:
          s[at] = rng();
          break;
        case 1:
          s.erase(at, rng() % 40);
          break;
        case 2:
          s.insert(at, s.substr(rng() % s.size(), rng() % 60));
          break;
        case 3:
          s[at] = ","[0];
          break;
        default:
          s[at] = "0123456789.-*$"[rng() % 14];
      }
    }
    if (round % 3 == 0) {  // damaged fields with a right checksum
      std::string fixedUp;
      for (size_t from = 0; from < s.size();) {
        const size_t end = std::min(s.find('\n', from), s.size());
        std::string line = s.substr(from, end - from);
        const size_t star = line.rfind('*');
        if (line.size() > 1 && line[0] == '$' && star != std::string::npos) line = sentence(line.substr(1, star - 1));
        fixedUp += line;
        from = end + 1;
      }
      s = fixedUp;
    }
    for (size_t at = 0; at < s.size();) {
      const size_t n = std::min<size_t>(1 + rng() % 200, s.size() - at);
      const std::string exact(s, at, n);  // ASan sees any read beyond
      h.engine.feed(exact.data(), n, h.ms);
      at += n;
    }
    h.ms += rng() % 1500;
    h.utc++;
    h.engine.tick(h.ms);
    const Status st = h.engine.status();
    sane &= fabs(st.fix.latitude) <= 90 && fabs(st.fix.longitude) <= 180 && st.fix.speedKmh >= 0 &&
            st.fix.speedKmh < 2000 && st.fix.courseDeg >= 0 && st.fix.courseDeg < 360 &&
            fabsf(st.fix.altitudeM) <= 18000 && st.satellitesUsed <= 99;
  }
  h.engine.stop(h.ms);
  check(sane, "gps: 30000 damaged bursts, no absurd value");
  check(gpx(h.track().file).valid, "gps: and a valid file");
  clean();
}

// ---------------------------------------------------------------- Walks

static void testFixQuality() {
  Hike h(kPerfect);
  check(!h.engine.talking() && h.engine.status().searchingS == 0, "gps: silent at power-on");
  h.fix = false;
  h.stay(20);
  Status s = h.engine.status();
  check(h.engine.talking() && h.engine.epochs() >= 19 && !s.fix.valid && s.searchingS == 20 && s.satellitesSeen == 2 &&
            s.bestSignalDb == 21 && s.fixAgeS == UINT32_MAX,
        "gps: searching, two satellites heard");
  h.fix = true;
  h.walker.east = 3000;  // a first position 3 km away
  h.stay(1);
  h.walker.east = 0;
  h.stay(2);
  const bool waiting = !h.engine.status().fix.valid;
  h.stay(2);
  s = h.engine.status();
  check(waiting && s.fix.valid && fabs(s.fix.longitude - kLongitude) < 1e-6 && s.fix.hasAltitude &&
            s.satellitesUsed == 14 && s.satellitesSeen == 14,
        "gps: isolated first position ignored, then a fix");
  h.walker.north = 800;
  h.stay(2);
  const double jumped = h.engine.status().fix.latitude;
  h.walker.north = 0;
  h.stay(1);
  check(fabs(jumped - kLatitude) < 1e-6 && h.engine.status().fix.valid, "gps: a jump of two seconds is not shown");
  h.walker.north = 800;
  h.stay(15);
  check(fabs(h.engine.status().fix.latitude - kLatitude) > 0.007, "gps: a jump that lasts is believed");

  Hike w(kOpen);
  w.stay(30);
  const uint32_t before = w.engine.revision();
  int zero = 0;
  for (int i = 0; i < 600; i++) {
    w.stay(1);
    zero += w.engine.status().fix.speedKmh == 0;
  }
  check(zero == 600 && w.engine.revision() - before <= 600,
        "gps: speed 0 when standing, one revision per second at most");
  w.walk(90, 100, 4);
  s = w.engine.status();
  printf("       walking at 4 km/h to the east: %.1f km/h, %.0f degrees\n", s.fix.speedKmh, s.fix.courseDeg);
  check(fabsf(s.fix.speedKmh - 4) < 0.7f && s.fix.hasCourse && fabsf(s.fix.courseDeg - 90) < 45,
        "gps: speed and course when walking");
  w.fix = false;
  w.stay(4);
  const bool still = w.engine.status().fix.valid;
  w.stay(3);
  check(still && !w.engine.status().fix.valid && w.engine.status().fix.speedKmh == 0,
        "gps: position dropped after five seconds without satellites");

  // GGA only: speed and course from the positions.
  Engine e;
  e.powered(true, 0);
  for (int i = 0; i < 120; i++) {
    const std::string g =
        sentence("GNGGA," + format("1200%02d", i % 60) + "," + Module::coordinate(kLatitude, 2, "NS") + "," +
                 Module::coordinate(kLongitude + i * 1.4 / 78475, 3, "EW") + ",1,09,1.0,500.0,M,,M,,");
    e.feed(g.data(), g.size(), 1000 * i);
    e.tick(1000 * i + 500);
  }
  check(fabsf(e.status().fix.speedKmh - 5) < 0.3f && fabsf(e.status().fix.courseDeg - 90) < 2,
        "gps: GGA only, speed from the positions");
}

// About 10 km and 650 m of climb in hairpins, with stops.
static void mountain(Hike &h, const std::function<void(int)> &pause) {
  h.walk(20, 1500, 5, 0.03);
  pause(120);
  for (int i = 0; i < 40; i++) h.walk(i % 2 ? 80 : -40, 70, 3, 0.17);
  pause(1200);
  h.walk(100, 1200, 4, 0.02);
  for (int i = 0; i < 20; i++) h.walk(i % 2 ? 150 : 260, 90, 4.5, -0.2);
  h.walk(200, 2500, 5, -0.04);
  pause(300);
  h.walk(170, 800, 5, 0);
}

struct Error {
  double worst = 0, sum = 0;
  int n = 0;
  void add(double v) {
    sum += v;
    n++;
    if (fabs(v) > fabs(worst)) worst = v;
  }
};

static void testWalks() {
  for (const auto &c : {std::make_pair("open sky", kOpen), std::make_pair("forest", kForest)}) {
    Error distance, ascent, descent, moving, file;
    bool valid = true;
    for (uint32_t seed = 1; seed <= 20; seed++) {
      Hike h(c.second, seed);
      h.stay(30);
      h.start();
      mountain(h, [&](int s) { h.stay(s); });
      h.engine.stop(h.ms);
      const Track t = h.track();
      distance.add(100 * (t.distanceM / h.distance - 1));
      ascent.add(100 * (t.ascentM / h.ascent - 1));
      descent.add(100 * (t.descentM / h.descent - 1));
      moving.add(100 * (t.movingS / h.moving - 1));
      const Gpx g = gpx(t.file);
      file.add(100 * (g.metres / h.distance - 1));
      valid &= g.valid && g.points == static_cast<int>(t.points) && g.segments == 1;
      if (seed == 1)
        printf("       walk of %.0f m, +%.0f -%.0f m, %.0f s moving: %u points\n", h.distance, h.ascent, h.descent,
               h.moving, t.points);
      clean();
    }
    printf(
        "       %s, 20 walks, mean (worst) error: distance %+.1f (%+.1f) %%, ascent %+.1f (%+.1f) %%, descent %+.1f "
        "(%+.1f) %%, moving time %+.1f (%+.1f) %%\n",
        c.first, distance.sum / 20, distance.worst, ascent.sum / 20, ascent.worst, descent.sum / 20, descent.worst,
        moving.sum / 20, moving.worst);
    const bool open = c.second.hdop < 1;
    check(valid && fabs(distance.worst) < (open ? 4 : 8) && fabs(ascent.worst) < (open ? 12 : 20) &&
              fabs(moving.worst) < 8,
          "gps: walk close to the truth");
  }
}

static void testStill() {
  for (const auto &c : {std::make_pair("open sky", kOpen), std::make_pair("forest", kForest)}) {
    double sum = 0, worst = 0, up = 0;
    for (uint32_t seed = 1; seed <= 20; seed++) {
      Hike h(c.second, seed);
      h.stay(60);
      h.start();
      h.stay(3600);
      h.engine.stop(h.ms);
      const Track t = h.track();
      sum += t.distanceM;
      worst = std::max<double>(worst, t.distanceM);
      up = std::max<double>(up, t.ascentM);
      clean();
    }
    printf("       one hour standing still, %s: %.0f m on average, %.0f m at worst, ascent %.0f m at worst\n", c.first,
           sum / 20, worst, up);
    check(c.second.hdop < 1 ? worst <= 10 : worst <= 100, "gps: standing still adds almost nothing");
  }
}

static void testTrack() {
  Hike h(kOpen);
  check(h.track().state == Recording::Idle && h.track().file.empty(), "gps: no recording at first");
  h.fix = false;
  check(h.engine.start(h.ms) == Result::Ok, "gps: recording starts without a position");
  h.stay(60);
  check(h.track().points == 0 && h.track().durationS == 60 && files().empty(), "gps: no point, no file");
  h.engine.stop(h.ms);
  check(files().empty() && h.track().file.empty(), "gps: stopped without a point: no file");
  h.fix = true;
  h.engine.start(h.ms);
  h.stay(15);
  check(h.track().file == "/tracks/2026-12-25_1006.gpx" && gpx(h.track().file).valid,
        "gps: file created at the first point, in local time");
  h.walk(90, 500);

  // Tunnel of 400 m.
  h.fix = false;
  h.walk(90, 400);
  h.fix = true;
  h.walk(90, 300);
  h.stay(20);
  Track t = h.track();
  printf("       tunnel: %u m for %.0f m\n", t.distanceM, h.distance);
  check(fabs(t.distanceM / h.distance - 1) < 0.06 && fabs(t.movingS / h.moving - 1) < 0.1,
        "gps: tunnel crossed in a straight line");

  h.engine.pause(h.ms);
  const Track paused = h.track();
  h.walk(0, 1000);
  t = h.track();
  check(t.state == Recording::Paused && t.points == paused.points && t.distanceM == paused.distanceM &&
            t.durationS == paused.durationS && t.movingS == paused.movingS,
        "gps: nothing counted during a pause");
  h.engine.resume(h.ms);
  h.walk(90, 300);
  h.engine.stop(h.ms);
  t = h.track();
  const Gpx g = gpx(t.file);
  check(g.valid && g.segments == 2 && g.points == static_cast<int>(t.points) &&
            contents(t.file).find("<?next") == std::string::npos,
        "gps: a pause starts a segment");
  check(fabs(static_cast<double>(t.distanceM) - paused.distanceM - 300) < 30,
        "gps: the way walked during the pause is not counted");
  int gaps = 0;
  for (const Point &p : h.engine.shape(200)) gaps += p.gap;
  check(gaps == 1, "gps: the gap is in the shape");

  Hike again(kOpen);
  again.utc = h.utc - h.utc % 60;
  again.stay(12);
  again.start();
  again.stay(5);
  const std::string name = again.track().file;
  again.engine.stop(again.ms);
  again.start();
  again.stay(5);
  again.engine.stop(again.ms);
  check(again.track().file == name.substr(0, name.size() - 4) + "_2.gpx" && gpx(name).valid &&
            gpx(again.track().file).valid,
        "gps: an existing file is never overwritten");
  clean();

  Hike year(kOpen, 1, UINT32_MAX - 300000);
  year.utc = 1798757700;  // 22:55 UTC: 23:55 in France
  year.stay(12);
  year.start();
  year.walk(0, 6000, 5);
  year.engine.stop(year.ms);
  t = year.track();
  const Gpx y = gpx(t.file);
  check(t.file == "/tracks/2026-12-31_2355.gpx" && y.valid && y.segments == 1 && y.first.substr(0, 4) == "2026" &&
            y.last.substr(0, 4) == "2027" && fabs(t.distanceM / year.distance - 1) < 0.05 &&
            llabs(static_cast<int64_t>(t.durationS) - static_cast<int64_t>(year.moving)) <= 1,
        "gps: New Year and wrap of millis() during a track");
  clean();
}

// Taveuni, Fiji: south, and across the 180th meridian. Then far north, where a degree of longitude is short.
static void testFarAway() {
  for (const auto &c :
       {std::make_pair(-16.85, 179.995), std::make_pair(-16.85, -179.995), std::make_pair(78.2, 15.6)}) {
    Hike h(kOpen);
    h.module.latitude0 = c.first;
    h.module.longitude0 = c.second;
    h.module.eastPerDegree = 111320 * cos(c.first * M_PI / 180);
    h.stay(20);
    h.start();
    const double heading = c.second < 0 ? 270 : 90;
    h.walk(heading, 3000);
    h.engine.stop(h.ms);
    const Track t = h.track();
    const Point end = h.engine.shape(2).back();
    const Gpx g = gpx(t.file);
    check(g.valid && g.segments == 1 && fabs(t.distanceM / h.distance - 1) < 0.05 &&
              hypot(end.eastM - h.walker.east, end.northM - h.walker.north) < 40,
          format("gps: walk of 3 km from %.2f, %.3f", c.first, c.second).c_str());
    clean();
  }
}

static void testTurnedOff() {
  Hike h(kOpen);
  h.stay(20);
  h.engine.powered(false, h.ms);
  h.engine.powered(true, h.ms + 86400000);
  check(h.engine.status().fixAgeS == UINT32_MAX, "gps: turned off, the position is forgotten");
  h.ms += 86400000;
  h.engine.setInterval(5);
  h.stay(20);
  h.start();
  h.stay(5);
  h.engine.powered(false, h.ms);
  check(h.track().points == 1 && h.engine.status().fixAgeS < 5,
        "gps: resting between two points, the position is kept");
  h.engine.stop(h.ms);
  check(h.engine.status().fixAgeS == UINT32_MAX, "gps: stopped while resting, the position is forgotten");
  clean();
}

// The GPS is powered every `minutes`, as the service does.
static void rest(Hike &h, int minutes, int coldS, const std::function<void(bool)> &second, int *onS = nullptr) {
  h.engine.powered(true, h.ms);
  h.module.set({h.module.east.sigma, h.module.vEast.sigma, h.module.up.sigma, h.module.hdop, h.module.used});
  int on = 0;
  while (!h.engine.pointSaved() && on < 180) {
    h.fix = on >= coldS;
    second(true);
    on++;
  }
  if (!h.engine.pointSaved()) h.engine.missed();
  if (onS) *onS += on;
  h.engine.powered(false, h.ms);
  for (Drift *d : {&h.module.east, &h.module.north, &h.module.up}) d->step(h.module.rng, minutes * 60 - on);
  for (int i = on; i < minutes * 60; i++) second(false);
}

static void testInterval() {
  for (const int minutes : {2, 5, 10, 30}) {
    Error distance, ascent, moving;
    int onS = 0, wakes = 0;
    bool valid = true;
    for (uint32_t seed = 1; seed <= 10; seed++) {
      Hike h(kOpen, seed);
      h.engine.powered(false, h.ms);
      h.engine.setInterval(minutes);
      h.start();
      int t = 0;
      const auto second = [&](bool on) {  // 5 h: hairpins up, half an hour of rest, down
        t++;
        if (t < 7200)
          h.step(t / 90 % 2 ? 80 : -40, 3, 0.15, 1);
        else if (t > 9000)
          h.step(200, 4.5, -0.08, 1);
        else
          h.walker.speed = 0;
        h.second(on);
      };
      while (t < 18000) {
        rest(h, minutes, 5, second, &onS);
        wakes++;
      }
      h.engine.stop(h.ms);
      const Track k = h.track();
      distance.add(100 * (k.distanceM / h.distance - 1));
      ascent.add(100 * (k.ascentM / h.ascent - 1));
      moving.add(100 * (k.movingS / h.moving - 1));
      const Gpx g = gpx(k.file);
      valid &= g.valid && g.segments == 1 && g.points == static_cast<int>(k.points) &&
               static_cast<int>(k.points) == 18000 / (minutes * 60) && h.engine.status().missedPoints == 0 &&
               k.durationS >= 18000;
      clean();
    }
    printf(
        "       every %2d min, mean (worst): distance %+.0f (%+.0f) %%, ascent %+.0f (%+.0f) %%, moving time %+.0f "
        "(%+.0f) %%, on %.0f s per point (first fix after 5 s)\n",
        minutes, distance.sum / 10, distance.worst, ascent.sum / 10, ascent.worst, moving.sum / 10, moving.worst,
        double(onS) / wakes);
    check(valid && ascent.worst < 15, "gps: long hike, one point per wake-up, a single segment");
  }
  Hike h(kOpen);
  h.engine.powered(false, h.ms);
  h.engine.setInterval(5);
  h.start();
  const auto still = [&](bool on) { h.second(on); };
  for (int i = 0; i < 24; i++) rest(h, 5, 30, still);
  Track t = h.track();
  check(t.points == 24 && t.distanceM < 30 && t.movingS < 60, "gps: long hike, two hours in the same place");
  h.module.set({15, 0.5, 20, 4, 4});  // poor sky: the point is late, but it comes
  int onS = 0;
  rest(h, 5, 30, still, &onS);
  check(h.track().points == 25 && onS > 60 && onS < 80, "gps: long hike, a poor position is accepted after a while");
  rest(h, 5, 1000, still);
  check(h.track().points == 25 && h.engine.status().missedPoints == 1 && !h.engine.pointSaved(),
        "gps: long hike, no satellites: point missed");
  h.engine.powered(true, h.ms);
  h.module.set(kOpen);
  h.fix = true;
  h.stay(700);  // the power stays on, with the radio
  check(h.track().points >= 27 && h.track().points <= 28, "gps: long hike with the power always on: same interval");
  h.engine.setInterval(0);
  h.walk(0, 200);
  check(h.track().points > 40 && !h.engine.pointSaved(), "gps: back to continuous during the track");
  h.engine.stop(h.ms);
  check(gpx(h.track().file).valid && gpx(h.track().file).segments == 1, "gps: long hike, valid file");
  clean();
}

// As on the board: four kinds of sentences, light sleep between the bursts, damaged ones.
static std::string only4(const std::string &burst) {
  std::string out;
  for (size_t at = 0; at < burst.size();) {
    const size_t end = burst.find('\n', at) + 1;
    const std::string kind = burst.substr(at + 3, 3);
    if (kind == "GGA" || kind == "GSA" || kind == "GSV" || kind == "RMC") out += burst.substr(at, end - at);
    at = end;
  }
  return out;
}

static void testBursts() {
  for (const bool fix : {false, true})
    for (const bool four : {false, true})
      for (const int wake : {200, 990}) {  // tick() often, or only just before the next burst
        Engine e;
        Module m(kOpen);
        uint32_t ms = 1000;
        e.powered(true, ms);
        bool each = true;
        for (int i = 1; i <= 100; i++) {
          std::string s = m.burst(kChristmas + i, {}, fix);
          if (four) s = only4(s);
          e.feed(s.data(), s.size(), ms + 100);
          each &= e.epochs() == static_cast<uint32_t>(i);
          e.tick(ms + wake);
          each &= e.epochs() == static_cast<uint32_t>(i);
          ms += 1000;
        }
        if (!each)
          check(false, format("gps: one epoch per burst (fix %d, four sentences %d, tick at %d): %u", fix, four, wake,
                              e.epochs())
                           .c_str());
      }
  std::mt19937 rng(9);
  for (const bool fix : {false, true}) {
    Engine e;
    Module m(kOpen);
    uint32_t ms = 1000;
    e.powered(true, ms);
    int complete = 0;
    for (int i = 0; i < 500; i++) {  // the start or the end of the burst is lost, one time out of two
      std::string s = only4(m.burst(kChristmas + i, {}, fix));
      if (rng() % 2) s = rng() % 2 ? s.substr(rng() % s.size()) : s.substr(0, rng() % s.size());
      complete += s.find("RMC,") != std::string::npos ||
                  (s.find("GGA,") != std::string::npos && s.find("\r") != std::string::npos);
      e.feed(s.data(), s.size(), ms + 100);
      e.tick(ms + 950);
      ms += 1000;
    }
    if (abs(static_cast<int>(e.epochs()) - complete) > 40)
      check(false, format("gps: damaged bursts counted: %u for %d", e.epochs(), complete).c_str());
  }
  check(true, "gps: one epoch per burst, four sentences or all, with or without a fix");

  Hike h(kOpen);
  h.stay(20);
  h.engine.powered(false, h.ms);
  h.engine.powered(true, h.ms);
  Status s = h.engine.status();
  check(s.bestSignalDb == 0 && s.satellitesSeen == 0 && s.satellitesUsed == 0 && h.engine.epochs() == 0 &&
            !h.engine.talking(),
        "gps: signal and satellites forgotten at power-on");
  h.engine.tick(h.ms + 45000);
  check(h.engine.status().bestSignalDb == 0, "gps: and still zero after 45 s of silence");

  // Attempts of 90 s, half of the bursts damaged, cold start in 60 s.
  Error onTime;
  int missed = 0;
  for (uint32_t seed = 1; seed <= 100; seed++) {
    Module m(kOpen, seed);
    Engine e;
    uint32_t ms = 0;
    e.setInterval(2);
    e.powered(true, ms);
    e.start(ms);
    int t = 0;
    for (; t < 90 && !e.pointSaved(); t++) {
      std::string b = only4(m.burst(kChristmas + t, {}, t >= 60));
      if (m.rng() % 2) {
        const size_t at = m.rng() % b.size();
        b.erase(at, m.rng() % 200);
      }
      e.feed(b.data(), b.size(), ms + 100);
      e.tick(ms + 900);
      ms += 1000;
    }
    missed += !e.pointSaved();
    onTime.add(t);
    e.stop(ms);
    const std::string file = e.status().track.file;
    if (!file.empty() && contents(file).find("<ele>") == std::string::npos)
      check(false, "gps: altitude in a point despite damaged sentences");
  }
  clean();
  printf("       cold start of 60 s, half of the bursts damaged: point after %.0f s on average, %.0f at worst\n",
         onTime.sum / onTime.n, onTime.worst);
  check(missed == 0, "gps: long hike, damaged bursts: point saved within an attempt of 90 s");
}

// ---------------------------------------------------------------- SD card in trouble

static void testCard() {
  Hike h(kOpen);
  h.stay(20);
  storage::sim::failing = true;
  check(h.engine.start(h.ms) == Result::NoCard, "gps: no card, no recording");
  storage::sim::failing = false;
  h.start();
  h.walk(0, 300);
  storage::sim::failing = true;
  h.walk(0, 1000);
  check(h.track().error && h.track().state == Recording::Active, "gps: card removed: said, and the recording goes on");
  storage::sim::failing = false;
  h.walk(0, 300);
  check(!h.track().error, "gps: card back");
  h.engine.stop(h.ms);
  Gpx g = gpx(h.track().file);
  check(g.valid && g.points == static_cast<int>(h.track().points) && files().size() == 1, "gps: no point lost");
  clean();

  Hike other(kOpen);
  other.stay(20);
  other.start();
  other.walk(0, 300);
  storage::sim::failing = true;
  other.walk(0, 100);
  storage::sim::failing = false;
  clean();  // an empty card
  other.walk(0, 300);
  other.engine.stop(other.ms);
  g = gpx(other.track().file);
  check(g.valid && g.points > 20 && !other.track().error, "gps: another card: a new file");
  clean();

  Hike full(kOpen);
  full.stay(20);
  full.start();
  full.walk(0, 300);
  bool valid = true, error = false;
  for (uint32_t space = 0; space < 3000; space += 211) {
    storage::sim::freeBytes = space;
    full.walk(0, 120);
    error |= full.track().error != nullptr;
    valid &= gpx(full.track().file).valid;
  }
  storage::sim::freeBytes = UINT32_MAX;
  full.walk(0, 120);
  full.engine.stop(full.ms);
  g = gpx(full.track().file);
  check(valid && error && g.valid && g.points == static_cast<int>(full.track().points),
        "gps: full card: file still valid, then complete");
  clean();

  Hike lost(kOpen);
  lost.stay(20);
  lost.start();
  storage::sim::failing = true;
  const long before = liveBlocks;
  for (int i = 0; i < 200; i++) lost.walk(i * 90, 150, 5);
  const Track t = lost.track();
  storage::sim::failing = false;
  lost.stay(120);
  lost.engine.stop(lost.ms);
  g = gpx(lost.track().file);
  printf("       six hours without a card: %d points kept out of %u\n", g.points, t.points);
  check(g.valid && g.points > 512 && g.points < 1100 && liveBlocks - before < 50,
        "gps: hours without a card: bounded memory, thinner track");
  clean();
}

// The power is cut after each sector in turn: the file must be readable and lose at most the last batch.
static void testPowerCut() {
  int cuts = 0, readable = 0, most = 0;
  bool complete = false;
  for (int limit = 0; !complete; limit++) {
    std::mt19937 rng(limit);
    Hike h(kOpen, 5);
    h.stay(20);
    h.start();
    h.walk(0, 100);
    storage::sim::sectorsLeft = limit;
    int before = 0;
    for (int i = 0; i < 12 && !storage::sim::failing; i++) {
      before = h.track().points;
      h.walk(i * 70, 70, 4);
      if (i == 5) h.engine.pause(h.ms), h.engine.resume(h.ms);
    }
    if (!storage::sim::failing) h.engine.stop(h.ms);
    complete = !storage::sim::failing;
    storage::sim::failing = false;
    storage::sim::sectorsLeft = -1;
    const std::string s = contents(h.track().file);
    const Gpx g = parse(s);
    cuts++;
    readable += g.valid;
    most = std::max(most, before - g.points);
    if (!g.valid)
      printf("       cut after %d sectors: ...%s\n", limit, s.substr(s.size() > 300 ? s.size() - 300 : 0).c_str());
    // The engine left alone would now continue this file.
    clean();
  }
  printf("       power cut at %d places: %d files readable, at most %d points lost\n", cuts, readable, most);
  check(cuts > 40 && readable == cuts && most <= 12, "gps: power cut during any write: valid file");

  // A cut (card pulled out) at each place, then the card comes back: nothing lost.
  bool same = true;
  for (int limit = 0; limit < 40; limit++) {
    Hike h(kOpen, 6);
    h.stay(20);
    h.start();
    h.walk(0, 100);
    storage::sim::sectorsLeft = limit;
    h.walk(0, 300);
    storage::sim::failing = false;
    storage::sim::sectorsLeft = -1;
    h.walk(0, 200);
    h.engine.stop(h.ms);
    const Gpx g = gpx(h.track().file);
    same &= g.valid && g.points == static_cast<int>(h.track().points) && files().size() == 1;
    clean();
  }
  check(same, "gps: card pulled out during any write, then back: complete file");
}

// Another engine on the same file, as after a restart. The hike goes on.
static bool restart(Hike &h, int awayS, bool paused = false, bool wanted = true, bool clock = true) {
  if (wanted) h.engine.pause(h.ms);
  const std::string path = h.track().file;
  h.engine.~Engine();
  new (&h.engine) Engine;
  h.ms = 3000;
  h.utc += awayS;
  const bool ok = h.engine.reopen(path, paused, clock ? awayS : -1, h.ms);
  h.engine.powered(true, h.ms);
  return ok;
}

static void testRestart() {
  const auto close = [](double a, double b, double tolerance) { return fabs(a - b) <= tolerance; };
  Hike h(kOpen), whole(kOpen);
  for (Hike *each : {&whole, &h}) {
    each->stay(20);
    each->start();
    const int64_t begun = each->utc;
    bool ok = true;
    for (int i = 0; i < 6; i++) {
      each->walk(i * 50, 800, 4, i % 2 ? -0.1 : 0.15);
      if (each != &h) continue;
      const Track before = h.track();
      const size_t shape = h.engine.shape(300).size();
      ok &= restart(h, 12, false, i % 2);
      const Track t = h.track();
      ok &= t.state == Recording::Active && t.file == before.file && close(t.distanceM, before.distanceM, 60) &&
            close(t.ascentM, before.ascentM, 15) && close(t.descentM, before.descentM, 15) &&
            close(t.durationS, before.durationS, 50) && close(t.movingS, before.movingS, 90) &&
            close(h.engine.shape(300).size(), shape, 6);
      h.walk(i * 50, 30);
    }
    if (each == &h) check(ok, "gps: restart: same track, same figures");
    each->engine.stop(each->ms);
    const Track t = each->track();
    printf("       %s: %u m, +%u -%u m, %u s for %lld, moving %u s for %.0f, %u points\n",
           each == &h ? "6 restarts" : "no restart", t.distanceM, t.ascentM, t.descentM, t.durationS,
           static_cast<long long>(each->utc - begun), t.movingS, each->moving, t.points);
    const Gpx g = gpx(t.file);
    check(g.valid && g.points == static_cast<int>(t.points) && g.segments == 1 &&
              close(t.distanceM, each->distance, each->distance * 0.03) && close(t.durationS, each->utc - begun, 5) &&
              close(t.movingS, each->moving, each->moving * 0.06) &&
              close(t.ascentM, each->ascent, each->ascent * 0.15),
          "gps: restart: one file, one segment, right figures at the end");
  }
  check(files().size() == 2, "gps: restart: no other file");
  clean();

  Hike p(kOpen);
  p.stay(20);
  p.start();
  p.walk(0, 300);
  p.engine.pause(p.ms);
  const Track before = p.track();
  bool ok = restart(p, 1800, true) && p.track().state == Recording::Paused;
  p.walk(90, 200);
  ok &= p.track().points == before.points && p.track().distanceM == before.distanceM;
  p.engine.resume(p.ms);
  p.walk(0, 200);
  p.engine.stop(p.ms);
  Gpx g = gpx(p.track().file);
  check(ok && g.valid && g.segments == 2 && close(p.track().durationS, before.durationS, 260),
        "gps: restart during a pause: still paused, then another segment");
  check(!restart(p, 10), "gps: a finished track is not continued");
  clean();

  Hike moved(kOpen);  // by car during a pause
  moved.stay(20);
  moved.start();
  moved.walk(0, 300);
  moved.engine.pause(moved.ms);
  moved.walker.east += 5000;
  moved.engine.resume(moved.ms);
  moved.walk(0, 300);
  const uint32_t onFoot = moved.track().distanceM;
  ok = restart(moved, 10);
  check(ok && onFoot < 700 && close(moved.track().distanceM, onFoot, 5),
        "gps: restart after a pause: the way made during the pause still does not count");
  clean();

  Hike late(kOpen);
  late.stay(20);
  late.start();
  late.walk(0, 300);
  check(!restart(late, 3 * 3600) && late.track().state == Recording::Idle && !late.track().points &&
            late.track().file.empty(),
        "gps: restart the next day: another track");
  clean();

  Hike rest(kOpen);  // hours without a point, but recording: a short restart changes nothing
  rest.stay(20);
  rest.start();
  rest.walk(0, 300);
  rest.stay(4 * 3600);
  ok = restart(rest, 10);
  rest.walk(0, 300);
  rest.engine.pause(rest.ms);
  ok &= close(rest.track().durationS, 4 * 3600 + 550, 10) && close(rest.track().distanceM, 600, 30);
  check(ok, "gps: restart after a long rest: same track, right duration");
  check(restart(rest, 5 * 3600, true) && rest.track().state == Recording::Paused,
        "gps: a pause lasts as long as one likes");
  clean();

  Hike unknown(kOpen);
  unknown.stay(20);
  unknown.start();
  unknown.walk(0, 300);
  const uint32_t walked = unknown.track().distanceM, lasted = unknown.track().durationS;
  ok = restart(unknown, 7 * 24 * 3600, false, true, false);
  unknown.walker.east += 5000;
  unknown.walk(0, 100);
  unknown.engine.stop(unknown.ms);
  g = gpx(unknown.track().file);
  check(ok && g.valid && g.segments == 2 && unknown.track().distanceM < walked + 200 &&
            unknown.track().durationS < lasted + 200,
        "gps: off for a week without a clock: the absence does not count");
  clean();

  Hike car(kOpen);
  car.stay(20);
  car.start();
  car.walk(0, 300);
  const uint32_t metres = car.track().distanceM;
  ok = restart(car, 600);
  car.walker.east += 20000;
  car.walk(0, 100);
  car.engine.stop(car.ms);
  g = gpx(car.track().file);
  check(ok && g.valid && g.segments == 2 && car.track().distanceM < metres + 200,
        "gps: moved too far during the restart: not linked");
  clean();

  Hike sparse(kOpen);
  sparse.engine.setInterval(5);
  sparse.stay(20);
  sparse.start();
  sparse.walk(0, 1500);
  const Track was = sparse.track();
  sparse.engine.pause(sparse.ms);
  const std::string path = was.file;
  Engine again;
  again.setInterval(5);
  ok = again.reopen(path, false, -1, 1000);
  const Track is = again.status().track;
  check(ok && is.points == was.points && close(is.distanceM, was.distanceM, 2) && close(is.movingS, was.movingS, 60),
        "gps: restart of a long hike, without a clock");
  clean();

  // Files that are not ours, or damaged: refused or read, never a crash.
  Hike source(kOpen);
  source.stay(20);
  source.start();
  source.walk(0, 400);
  source.engine.pause(source.ms);
  const std::string good = contents(source.track().file);
  std::mt19937 rng(7);
  int refused = 0, continued = 0;
  bool safe = true;
  for (int i = 0; i < 1500; i++) {
    std::string s = good;
    for (unsigned n = rng() % 4; n--;) s[rng() % s.size()] = rng();
    if (i % 3 == 0) s.resize(rng() % s.size());
    if (i % 5 == 0) s += std::string(rng() % 9000, " <\0x"[rng() % 4]);
    storage::write("/tracks/x.gpx", s);
    Engine e;
    if (!e.reopen("/tracks/x.gpx", false, -1, 1000)) {
      refused++;
      safe &= e.status().track.state == Recording::Idle && !e.status().track.points;
      continue;
    }
    continued++;
    safe &= e.status().track.points <= source.track().points;
  }
  printf("       damaged files: %d refused, %d continued\n", refused, continued);
  check(safe && refused > 300 && continued > 100, "gps: damaged files: refused or continued");
  storage::sim::failing = true;
  check(!Engine().reopen(source.track().file, false, 0, 1000), "gps: restart without a card: refused");
  clean();

  // The power is cut after each sector in turn, then the device restarts.
  int cuts = 0, most = 0, resumed = 0;
  ok = true;
  for (bool complete = false; !complete; cuts++) {
    Hike c(kOpen, 5);
    c.stay(20);
    c.start();
    c.walk(0, 100);
    storage::sim::sectorsLeft = cuts;
    int saved = 0;
    for (int i = 0; i < 6 && !storage::sim::failing; i++) saved = c.track().points, c.walk(i * 70, 70, 4);
    complete = !storage::sim::failing;
    storage::sim::failing = false;
    storage::sim::sectorsLeft = -1;
    if (!restart(c, 15, false, false)) {
      ok = false;
      printf("       cut after %d sectors: not continued\n", cuts);
    } else {
      resumed++;
      most = std::max(most, saved - static_cast<int>(c.track().points));
      c.walk(0, 200);
      c.engine.stop(c.ms);
      const Gpx after = gpx(c.track().file);
      ok &= after.valid && after.segments == 1 && after.points == static_cast<int>(c.track().points) &&
            files().size() == 1 && close(c.track().distanceM, c.distance, 40);
    }
    clean();
  }
  printf("       power cut at %d places: %d continued, at most %d points lost\n", cuts, resumed, most);
  check(ok && cuts > 15 && most <= 12, "gps: power cut during any write, then restart: the same file goes on");
}

static void testLongTrack() {
  Hike h(kOpen);
  h.stay(20);
  h.start();
  h.walk(0, 100);
  const long blocks = liveBlocks;
  long peak = 0;
  size_t largest = 0;
  bool ends = true;
  storage::sim::written = 0;
  for (int s = 0; s < 86400; s += 600) {  // 24 h at 6 km/h, in a wide spiral
    for (int i = 0; i < 600; i++) {
      h.step(s / 240.0 + i / 60.0, 6, 0, 1);
      h.second();
    }
    peak = std::max(peak, liveBlocks - blocks);
    for (const size_t max : {2, 3, 50, 200, 511, 2000}) {
      const std::vector<Point> p = h.engine.shape(max);
      largest = std::max(largest, p.size());
      ends &= p.size() <= max && p.size() >= 2 && p[0].eastM == 0 && p[0].northM == 0 &&
              hypot(p.back().eastM - h.walker.east, p.back().northM - h.walker.north) <
                  45 + 0.005 * hypot(h.walker.east, h.walker.north);
    }
  }
  {
    h.engine.pause(h.ms);
    const long start = liveBlocks;
    Engine again;
    check(again.reopen(h.track().file, false, 0, 1000) && again.status().track.points == h.track().points &&
              fabs(again.status().track.distanceM - 1.0 * h.track().distanceM) < 100 && liveBlocks - start < 10,
          "gps: 24 hours read back after a restart");
    h.engine.resume(h.ms);
  }
  h.engine.stop(h.ms);
  const Track t = h.track();
  const std::string s = contents(t.file);
  const Gpx g = parse(s);
  printf(
      "       24 h: %u points, %.1f km for %.1f, %zu KB, %d sectors written, shape of %zu points at most, %ld blocks\n",
      t.points, t.distanceM / 1000.0, h.distance / 1000, s.size() / 1024, storage::sim::written, largest, peak);
  check(g.valid && g.points == static_cast<int>(t.points) && peak < 10 && largest <= 514,
        "gps: 24 hours with bounded memory");
  check(ends, "gps: the shape has the start, the latest point and the size asked");
  check(h.engine.shape(0).empty() && h.engine.shape(1).size() == 1, "gps: shape of 0 or 1 point");
  clean();
}

void testGpsEngine() {
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  mkdir("sim/sd", 0755);
  clean();
  const long before = liveBlocks;
  testSentences();
  testTime();
  testHostile();
  testFixQuality();
  testTrack();
  testStill();
  testWalks();
  testFarAway();
  testTurnedOff();
  testInterval();
  testBursts();
  testCard();
  testPowerCut();
  testRestart();
  testLongTrack();
  check(liveBlocks == before, "gps: no memory block lost");
}
