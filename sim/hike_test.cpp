// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Hikes, without the interface: GPX files of any origin, simulated walks compared with the truth, sunset, restarts.
#include "hike_test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "gps/engine.h"
#include "gps_module.h"
#include "gps_sim.h"
#include "hal/storage.h"
#include "hike/route.h"
#include "hike/service.h"
#include "hike/sun.h"
#include "power_sim.h"
#include "sim.h"
#include "storage_sim.h"

using hike::guide;
using hike::State;

static constexpr double kEastPerDegree = 78475, kNorthPerDegree = 111143;
static constexpr char kRoute[] = "/routes/test.gpx";

struct Spot {
  double east, north, altitude;
};
using Path = std::vector<Spot>;

// ---------------------------------------------------------------- Routes

// Trails are never straight: the heading wanders. `slope`: gradient at this distance.
static Path trail(double metres, const std::function<double(double)> &heading,
                  const std::function<double(double)> &slope, uint32_t seed = 7) {
  std::mt19937 rng(seed);
  Drift bend{0.35, 8};
  Path path = {{0, 0, 1000}};
  for (double done = 0; done < metres; done += 10) {
    bend.step(rng);
    const double h = heading(done) + bend.value;
    const Spot &from = path.back();
    path.push_back({from.east + 10 * sin(h), from.north + 10 * cos(h), from.altitude + 10 * slope(done)});
  }
  return path;
}
static double rolling(double at) { return 0.12 * sin(at / 500); }
static Path oneWay() {
  return trail(12000, [](double at) { return 0.8 * sin(at / 900); }, rolling);
}
// Comes back exactly to its start.
static Path loop() {
  Path path = trail(10000, [](double at) { return at / 10000 * 2 * M_PI; }, rolling);
  const Spot end = path.back();
  for (size_t i = 0; i < path.size(); i++) {
    const double part = double(i) / (path.size() - 1);
    path[i].east -= end.east * part;
    path[i].north -= end.north * part;
    path[i].altitude -= (end.altitude - 1000) * part;
  }
  return path;
}
static Path thereAndBack(Path path) {
  for (size_t i = path.size() - 1; i-- > 0;) path.push_back(path[i]);
  return path;
}
static Path outAndBack() {
  return thereAndBack(trail(5000, [](double at) { return 0.8 * sin(at / 900); }, [](double) { return 0.1; }));
}
static Path eight() {
  Path path;
  for (int i = 0; i <= 1000; i++) {
    const double a = i * 2 * M_PI / 1000;
    path.push_back({1500 * sin(a), 1500 * sin(2 * a), 1000 + 200 * sin(a)});
  }
  return path;
}
// A path to a loop, and back by the same path.
static Path lollipop() {
  const Path stem = trail(2000, [](double) { return 0.3; }, [](double) { return 0.08; });
  Path path = stem;
  const Spot top = stem.back();
  for (int i = 1; i <= 500; i++) {
    const double a = i * 2 * M_PI / 500;
    path.push_back({top.east + 800 * (1 - cos(a)), top.north + 800 * sin(a), top.altitude + 100 * sin(a / 2)});
  }
  path.insert(path.end(), stem.rbegin() + 1, stem.rend());
  return path;
}
static Path hairpins() {
  Path path = {{0, 0, 1000}};
  for (int i = 0; i < 40; i++)
    for (int k = 0; k < 15; k++) {
      const Spot &p = path.back();
      path.push_back({p.east + (i % 2 ? -10 : 10), p.north + 2, p.altitude + 1.2});
    }
  return path;
}

static double length(const Path &path, size_t end = SIZE_MAX) {
  double sum = 0;
  for (size_t i = 1; i < path.size() && i <= end; i++)
    sum += hypot(path[i].east - path[i - 1].east, path[i].north - path[i - 1].north);
  return sum;
}
static Spot along(const Path &path, double at) {
  for (size_t i = 1; i < path.size(); i++) {
    const Spot &a = path[i - 1], &b = path[i];
    const double d = hypot(b.east - a.east, b.north - a.north);
    if (at <= d && d > 0) {
      const double t = std::max(0.0, at) / d;
      return {a.east + t * (b.east - a.east), a.north + t * (b.north - a.north),
              a.altitude + t * (b.altitude - a.altitude)};
    }
    at -= d;
  }
  return path.back();
}

static std::string points(const Path &path, const char *element = "trkpt", bool altitudes = true) {
  std::string s;
  for (const Spot &p : path) {
    s += format("<%s lat=\"%.7f\" lon=\"%.7f\">", element, kLatitude + p.north / kNorthPerDegree,
                kLongitude + p.east / kEastPerDegree);
    if (altitudes) s += format("<ele>%.1f</ele>", p.altitude);
    s += format("</%s>\n", element);
  }
  return s;
}
static std::string gpx(const std::string &body) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<gpx version=\"1.1\" creator=\"test\" "
         "xmlns=\"http://www.topografix.com/GPX/1/1\">" +
         body + "</gpx>\n";
}
static std::string track(const Path &path) {
  return gpx("<trk><name>Test</name><trkseg>" + points(path) + "</trkseg></trk>");
}

// ---------------------------------------------------------------- Board

static uint32_t ms = 1000;
static int64_t utc = kChristmas;

static void tick(int seconds = 1) {
  ms += seconds * 1000;
  utc += seconds;
  const time_t t = utc;
  localtime_r(&t, &powerSim.clock);
  hike::update(ms);
}
static void setClock(int64_t now) {
  utc = now;
  const time_t t = utc;
  localtime_r(&t, &powerSim.clock);
  powerSim.clockValid = true;
}
static bool finish() {
  for (int i = 0; i < 5000 && hike::busy(); i++) hike::update(ms += 10);
  return !hike::busy();
}
static bool open(const std::string &data) {
  storage::write(kRoute, data);
  gpsSim = GpsSim();
  hike::follow(kRoute);
  return finish() && guide().route == State::Ready;
}

struct Walk {
  Path path;
  std::mt19937 rng;
  Drift east, north;
  double kmh = 4;
  double lengthM;
  // Results
  double worst = 0, sum = 0;
  int samples = 0, alerts = 0, wrongWay = 0;
  bool wasOff = false;

  Walk(const Path &path, double noise, uint32_t seed = 1)
      : path(path), rng(seed), east{noise, 60}, north{noise, 60}, lengthM(length(path)) {
    for (Drift *d : {&east, &north}) d->step(rng, 1e6);
  }
  // One second there, then the guide is compared with the truth: `at` on the route, negative if unknown.
  void stand(const Spot &p, double speed, double at) {
    east.step(rng);
    north.step(rng);
    gpsSim.locate(kLatitude + (p.north + north.value) / kNorthPerDegree,
                  kLongitude + (p.east + east.value) / kEastPerDegree, p.altitude, speed, 0);
    tick();
    const hike::Guide g = guide();
    if (g.off && !wasOff) alerts++;
    wasOff = g.off;
    if (at < 0) return;
    const double error = fabs(lengthM - at - g.leftM);
    worst = std::max(worst, error);
    sum += error;
    samples++;
    wrongWay += g.backwards;
  }
  void walk(double from, double to) {
    const double step = kmh / 3.6 * (to > from ? 1 : -1);
    for (double at = from; (to - at) * step > 0; at += step) stand(along(path, at), kmh, at);
  }
  double hours() const { return samples / 3600.0; }
};

static void restart() { hike::begin(); }

// ---------------------------------------------------------------- Files

static void testFiles() {
  const Path way = {{0, 0, 100}, {300, 0, 150}, {300, 400, 130}, {800, 400, 210}};
  const auto is = [](const char *name, uint32_t metres, uint32_t ascent) {
    const hike::Guide g = guide();
    const bool ok = g.name == name && abs(static_cast<int>(g.totalM - metres)) <= 2 && g.totalAscentM == ascent;
    if (!ok)
      printf("       \"%s\" %u m +%u instead of \"%s\" %u m +%u\n", g.name.c_str(), g.totalM, g.totalAscentM, name,
             metres, ascent);
    return ok;
  };
  bool ok = open(track(way)) && is("Test", 1200, 130);
  check(ok && guide().hasAltitudes && !guide().loop && hike::line().size() == 4, "hike: plain track");

  // Komoot, Visorando, Garmin: order of the attributes, quotes, prefixes, one line, BOM, entities, extensions.
  std::string s =
      "\xEF\xBB\xBF<?xml version='1.0'?><!-- <trkpt lat='1' lon='1'/> --><g:gpx xmlns:g='x'><g:metadata>"
      "<g:name>Site</g:name><g:author><g:name>Someone</g:name></g:author></g:metadata><g:wpt lat='10' lon='10'>"
      "<g:ele>9</g:ele><g:name>Car park</g:name></g:wpt><g:trk><g:name><![CDATA[Tour]]> &amp; lac d&#39;Anne&#xe7;y"
      "</g:name><g:trkseg>";
  for (const Spot &p : way)
    s += format(
        "<g:trkpt  extra='a>b' lon = '%.6f'\tlat='%.6f' ><g:extensions><g:name>no</g:name><x:hr>90</x:hr>"
        "</g:extensions><g:ele> %.0f </g:ele></g:trkpt>",
        kLongitude + p.east / kEastPerDegree, kLatitude + p.north / kNorthPerDegree, p.altitude);
  check(open(s + "</g:trkseg></g:trk></g:gpx>") && is("Tour & lac d'Anneçy", 1200, 130),
        "hike: prefixes, quotes, BOM, entities, waypoints");

  const std::string rte = "<rte><name>Plan</name>" + points(way, "rtept") + "</rte>";
  ok = open(gpx(rte)) && is("Plan", 1200, 130);
  ok &= open(gpx("<metadata><name>All</name></metadata><rte><name>Outline</name>" + points({way[0], way[3]}, "rtept") +
                 "</rte><trk><trkseg>" + points(way) + "</trkseg></trk>")) &&
        is("All", 1200, 130);
  check(ok, "hike: route without a track, or before the track");
  // Garmin: the path between two points of the route is in an extension.
  s = "<rte><name>G</name>" + points({way[0]}, "rtept") + "</rte>";
  s.insert(s.rfind("</rtept>"), "<extensions><gpxx:RoutePointExtension>" + points({way[1], way[2]}, "gpxx:rpt", false) +
                                    "</gpxx:RoutePointExtension></extensions>");
  s.insert(s.rfind("</rte>"), points({way[3]}, "rtept"));
  check(open(gpx(s)) && is("G", 1200, 110), "hike: Garmin route with its shaping points");

  ok = open(gpx("<trk><trkseg>" + points(way, "trkpt", false) + "</trkseg></trk>")) && is("test", 1200, 0) &&
       !guide().hasAltitudes;
  Path zero = way;
  for (Spot &p : zero) p.altitude = 0;
  ok &= open(track(zero)) && !guide().hasAltitudes;
  check(ok, "hike: no altitudes, no name");
  s = track(way);
  s.replace(s.find("<ele>150.0"), 16, "<ele>-32768</ele>");
  ok = open(s) && is("Test", 1200, 110);
  s = track(way);
  s.insert(s.find("<trkpt"), "<trkpt lat=\"0\" lon=\"0\"/><trkpt lat=\"95\" lon=\"5\"/><trkpt lat=\"x\"/>");
  ok &= open(s) && is("Test", 1200, 130);
  check(ok, "hike: absurd altitudes and points ignored");

  ok = open(gpx("<trk><trkseg>" + points({way[0], way[1]}) + "</trkseg><trkseg>" + points({way[2], way[3]}) +
                "</trkseg></trk>")) &&
       guide().totalM == 800 && hike::line()[2].gap && !hike::line()[1].gap;
  hike::reverse();
  ok &= guide().totalM == 800 && guide().reversed && hike::line()[2].gap && !hike::line()[3].gap;
  check(ok, "hike: segments, and reversed");

  const Path mountain = oneWay();
  open(track(mountain));
  const uint32_t up = guide().totalAscentM, size = hike::line().size();
  float down, unused;
  hike::Route copy;
  copy.points = hike::line();
  copy.climb(copy.totalM(), unused, down);
  hike::reverse();
  const uint32_t reversedUp = guide().totalAscentM;
  hike::reverse();
  double ascent = 0;
  for (size_t i = 1; i < mountain.size(); i++) ascent += std::max(0.0, mountain[i].altitude - mountain[i - 1].altitude);
  printf("       12 km: +%u m for %.0f, %.0f m down, %u points kept of %zu\n", up, ascent, down, size, mountain.size());
  check(fabs(up - ascent) < 15 && reversedUp == lroundf(down) && guide().totalAscentM == up,
        "hike: ascent, the descent once reversed");
}

static void testWrongFiles() {
  const auto fails = [](const std::string &data) {
    storage::write(kRoute, data);
    hike::follow(kRoute);
    return finish() && guide().route == State::Failed && guide().error && *guide().error && hike::line().empty();
  };
  const std::string good = track(loop());
  bool ok = fails("") && fails("hello") && fails(gpx("")) && fails(std::string(100000, '<')) &&
            fails(gpx("<wpt lat=\"45\" lon=\"5\"/><wpt lat=\"46\" lon=\"5\"/>")) &&
            fails(gpx("<trk><trkseg><trkpt lat=\"45\" lon=\"5\"/></trkseg></trk>")) &&
            fails(gpx("<trk><trkseg><trkpt lat=\"45\" lon=\"5\"/><trkpt lat=\"45\" lon=\"5\"/></trkseg></trk>"));
  std::string wide;
  for (const char c : good) wide += c, wide += '\0';  // UTF-16
  ok &= fails(wide);
  check(ok, "hike: files without a route, refused with a reason");
  hike::follow("/routes/missing.gpx");
  check(finish() && guide().route == State::Failed && guide().name == "missing", "hike: missing file");

  storage::write(kRoute, good);
  storage::sim::failing = true;
  hike::follow(kRoute);
  check(finish() && guide().route == State::Failed, "hike: no card");
  storage::sim::failing = false;
  check(open(good.substr(0, good.size() / 2)) && guide().totalM > 4000, "hike: a truncated file is still a route");

  std::mt19937 rng(3);
  Path part = loop();
  part.resize(60);
  const std::string seed = track(part);
  bool finite = true;
  for (int i = 0; i < 1500; i++) {
    std::string s = seed;
    for (int k = rng() % 12; k >= 0; k--) {
      const size_t at = rng() % s.size();
      switch (rng() % 4) {
        case 0:
          s[at] = rng();
          break;
        case 1:
          s.erase(at, rng() % 40);
          break;
        case 2:
          s.insert(at, s.substr(rng() % s.size(), rng() % 200));
          break;
        default:
          s[at] = "0123456789.-<>/\"&;"[rng() % 18];
      }
    }
    if (!open(s)) continue;
    gpsSim.locate(kLatitude, kLongitude, 1000, 4, 0);
    tick();
    hike::reverse();
    tick();
    const hike::Guide g = guide();
    finite &= g.doneM <= g.totalM && g.leftM <= g.totalM && g.totalM <= 10000000 && g.offM < 50000000;
    for (const hike::LinePoint &p : hike::line())
      finite &= fabs(p.latitude) <= 90 && fabs(p.longitude) <= 180 && isfinite(p.atM) && isfinite(p.altitudeM);
  }
  check(finite, "hike: 1500 damaged files");
}

// A file larger than the memory: 1 point per second for days.
static void testHugeFile() {
  mkdir("sim/sd/routes", 0755);
  std::mt19937 rng(5);
  Drift noise{3, 60}, side{3, 60};
  const Path shape = trail(300000, [](double at) { return sin(at / 3000) + 0.6 * sin(at / 170); }, rolling);
  FILE *f = fopen("sim/sd/routes/huge.gpx", "wb");
  fputs("<gpx><trk><name>Huge</name><trkseg>", f);
  Path truth;
  double total = 0;
  Spot last = shape[0];
  for (size_t i = 1; i < shape.size(); i++)
    for (int k = 0; k < 6; k++) {
      const Spot &a = shape[i - 1], &b = shape[i];
      const double t = k / 6.0;
      noise.step(rng);
      side.step(rng);
      const Spot p = {a.east + t * (b.east - a.east) + noise.value, a.north + t * (b.north - a.north) + side.value,
                      a.altitude + t * (b.altitude - a.altitude)};
      truth.push_back(p);
      total += i + k > 1 ? hypot(p.east - last.east, p.north - last.north) : 0;
      last = p;
      fprintf(f,
              "<trkpt lat=\"%.7f\" lon=\"%.7f\"><ele>%.1f</ele><time>2026-07-14T08:00:00Z</time><extensions><hr>120"
              "</hr></extensions></trkpt>",
              kLatitude + p.north / kNorthPerDegree, kLongitude + p.east / kEastPerDegree, p.altitude);
    }
  fputs("</trkseg></trk></gpx>", f);
  const long size = ftell(f);
  fclose(f);
  gpsSim = GpsSim();
  hike::follow("/routes/huge.gpx");
  int steps = 0;
  for (; hike::busy(); steps++) hike::update(ms += 10);
  const std::vector<hike::LinePoint> &line = hike::line();
  // Worst distance between a point of the file and the simplified line, searched near the same progress.
  double worst = 0;
  size_t near = 1;
  for (size_t i = 0; i < truth.size(); i += 5) {
    const double e = truth[i].east, n = truth[i].north;
    double best = 1e9;
    size_t bestAt = near;
    for (size_t k = near > 20 ? near - 20 : 1; k < std::min(line.size(), near + 40); k++) {
      const double ae = (line[k - 1].longitude - kLongitude) * kEastPerDegree - e,
                   an = (line[k - 1].latitude - kLatitude) * kNorthPerDegree - n,
                   be = (line[k].longitude - kLongitude) * kEastPerDegree - e,
                   bn = (line[k].latitude - kLatitude) * kNorthPerDegree - n;
      const double de = be - ae, dn = bn - an;
      const double t = std::min(1.0, std::max(0.0, -(ae * de + an * dn) / std::max(1e-9, de * de + dn * dn)));
      const double d = hypot(ae + t * de, an + t * dn);
      if (d < best) best = d, bestAt = k;
    }
    near = bestAt;
    worst = std::max(worst, best);
  }
  printf(
      "       %.1f MB, %zu points: %zu kept, %d steps, %.1f km for 300 (%.1f with the noise), corners cut by %.1f m at "
      "most\n",
      size / 1e6, truth.size(), line.size(), steps, guide().totalM / 1000.0, total / 1000, worst);
  check(size > 20000000 && guide().name == "Huge" && line.size() <= hike::Builder::kMaxPoints &&
            fabs(guide().totalM - 300000.0) < 6000 && worst < 12,
        "hike: file of 20 MB in bounded memory");
  storage::remove("/routes/huge.gpx");
}

// A track of this device, still being recorded: also with a batch of points not yet visible.
static void testOwnTrack() {
  gps::Engine engine;
  Module module(kOpen);
  Walker walker;
  uint32_t now = 5000;
  int64_t time = kChristmas;
  engine.powered(true, now);
  const auto second = [&] {
    const std::string s = module.burst(time++, walker);
    engine.feed(s.data(), s.size(), now += 1000);
    engine.tick(now += 0);
  };
  for (int i = 0; i < 20; i++) second();
  engine.start(now);
  walker.speed = 1.2;
  for (int i = 0; i < 2000; i++) {
    walker.north += 1.2;
    second();
  }
  const std::string file = engine.file();
  hike::follow(file);
  const bool ok = finish() && guide().route == State::Ready && abs(static_cast<int>(guide().totalM) - 2350) < 100;
  std::string data;
  storage::read(file, data, 1 << 20);
  const std::string close = "</trkseg></trk></gpx>";
  data.insert(data.find(close) + close.size() + 1, "<?next " + points({{0, 90000, 0}, {0, 99000, 0}}) + close);
  check(ok && open(data) && guide().totalM < 2500, "hike: track being recorded");
  engine.stop(now);
  storage::remove(file);
  remove("sim/sd/tracks");
}

// ---------------------------------------------------------------- Following

static void testWalks() {
  struct Case {
    const char *name;
    Path path;
  } const cases[] = {{"one way", oneWay()}, {"loop", loop()},         {"out and back", outAndBack()},
                     {"eight", eight()},    {"lollipop", lollipop()}, {"hairpins", hairpins()}};
  bool near = true, quiet = true, arrives = true;
  for (const Case &c : cases) {
    const std::string file = track(c.path);
    for (const double noise : {3.0, 10.0, 15.0}) {
      double worst = 0, sum = 0, hours = 0;
      int samples = 0, alerts = 0, wrongWay = 0, arrived = 0;
      constexpr int kWalks = 6;
      for (int seed = 1; seed <= kWalks; seed++) {
        open(file);
        Walk w(c.path, noise, seed);
        for (int i = 0; i < 120; i++) w.stand(c.path[0], 0, 0);
        w.walk(0, w.lengthM);
        const bool early = guide().arrived && guide().doneM + 100 < guide().totalM;
        for (int i = 0; i < 300; i++) w.stand(c.path.back(), 0, w.lengthM);
        arrived += guide().arrived && !early && guide().leftM == 0;
        worst = std::max(worst, w.worst);
        sum += w.sum;
        samples += w.samples;
        hours += w.hours();
        alerts += w.alerts;
        wrongWay += w.wrongWay;
      }
      printf(
          "       %-12s noise %2.0f m: distance left wrong by %3.0f m on average, %4.0f at most; %d false alerts in"
          " %.0f h, %d s backwards, %d/%d arrived\n",
          c.name, noise, sum / samples, worst, alerts, hours, wrongWay, arrived, kWalks);
      near &= sum / samples < 10 + 2 * noise && (worst < 400 || noise > 10) && !wrongWay;
      quiet &= !alerts;
      arrives &= arrived == kWalks;
    }
  }
  check(near, "hike: distance left, on crossings, loops and the way back");
  check(quiet, "hike: no false alert with 15 m of noise");
  check(arrives, "hike: arrival, once");
}

static void testOffRoute() {
  const Path path = oneWay();
  const std::string file = track(path);
  bool ok = true;
  double longest = 0, farthest = 0, back = 0;
  for (const double noise : {3.0, 10.0, 15.0}) {
    for (int seed = 1; seed <= 5; seed++) {
      open(file);
      Walk w(path, noise, seed);
      w.walk(0, 3000);
      const Spot left = along(path, 3000);
      double d = 0, crossed = 0;
      while (!guide().off && d < 1000) {
        d += 4 / 3.6;
        w.stand({left.east + d, left.north, left.altitude}, 4, -1);
        crossed += d > 50;
      }
      longest = std::max(longest, crossed);
      farthest = std::max(farthest, d);
      for (; d < 500; d += 4 / 3.6) w.stand({left.east + d, left.north, left.altitude}, 4, -1);
      const hike::Guide g = guide();
      ok &= g.off && g.joined && g.offM > 200 && g.offM < 560 && g.backDeg > 180 && g.backDeg < 360 &&
            abs(static_cast<int>(g.doneM) - 3000) < 150;
      const int alerts = w.alerts;
      for (; d > 0; d -= 4 / 3.6) {
        w.stand({left.east + d, left.north, left.altitude}, 4, -1);
        if (guide().off) back = std::max(back, noise < 5 ? 0 : 500 - d);
      }
      w.worst = 0;
      w.walk(3000, 5000);
      ok &= !guide().off && w.worst < 150 && w.alerts == alerts && alerts == 1;
    }
  }
  printf("       leaving at a right angle at 4 km/h: alert %.0f s after 50 m at most, %.0f m from the route\n", longest,
         farthest);
  check(ok && longest < 90, "hike: off the route, then back on it");
}

static void testJoining() {
  const Path path = oneWay(), there = outAndBack(), round = loop();
  bool ok = true;
  for (int seed = 1; seed <= 5; seed++) {
    // From a car park 800 m away, then along the middle of the route.
    open(track(path));
    Walk w(path, 10, seed);
    const Spot at = along(path, 6000);
    for (double d = 800; d > 0; d -= 4 / 3.6) {
      w.stand({at.east + d, at.north, at.altitude}, 4, -1);
      if (d > 700) ok &= guide().placed && !guide().joined && guide().off && !guide().doneM && !guide().arrival;
    }
    w.walk(6000, 8000);
    ok &= guide().joined && !guide().off && w.worst < 100;
    // A shortcut to 10 km.
    const Spot from = along(path, 8000), to = along(path, 10000);
    for (double t = 0; t < 1; t += 0.001)
      w.stand(
          {from.east + t * (to.east - from.east) + 300 * sin(M_PI * t), from.north + t * (to.north - from.north), 1000},
          4, -1);
    w.worst = 0;
    w.walk(10000, 12000);
    ok &= w.worst < 150 && !w.wrongWay && !guide().off;
  }
  check(ok, "hike: joined in the middle, then a shortcut");

  double settled = 0;
  for (int seed = 1; seed <= 5; seed++) {
    // Turning back before the top: the rest is the way back.
    open(track(there));
    Walk w(there, 10, seed);
    w.walk(0, 3000);
    const double total = w.lengthM;
    int s = 0;
    for (double at = 3000; at > 100; at -= 4 / 3.6, s++) {
      w.stand(along(there, at), 4, -1);
      if (fabs(guide().leftM - at) > 100) settled = std::max(settled, 3000 - at);
    }
    ok &= guide().leftM < 250;
    // Joined on the way back.
    open(track(there));
    Walk back(there, 10, seed);
    back.walk(total - 3000, total - 2600);
    back.worst = 0;
    back.walk(total - 2600, total);
    ok &= back.worst < 100;
  }
  printf("       turning back before the top: known after %.0f m\n", settled);
  check(ok && settled < 350, "hike: out and back, cut short or joined on the way back");

  double told = 0;
  for (int seed = 1; seed <= 5; seed++) {
    for (const Path &p : {path, round}) {
      open(track(p));
      Walk w(p, 10, seed);
      const double from = &p == &path ? 9000 : w.lengthM;
      double at = from;
      for (; at > from - 1000 && !guide().backwards; at -= 4 / 3.6) w.stand(along(p, at), 4, -1);
      told = std::max(told, from - at);
      ok &= guide().backwards && !guide().arrived;
      hike::reverse();
      Path other = p;
      std::reverse(other.begin(), other.end());
      Walk r(other, 10, seed + 50);
      r.walk(r.lengthM - at, r.lengthM);
      ok &= r.worst < 100 && !r.wrongWay && !r.alerts && guide().arrived;
    }
  }
  printf("       walking backwards: told after %.0f m at most\n", told);
  check(ok && told < 400, "hike: backwards, then reversed");

  // Arrived, then home by the same way without a word to the device; or by car.
  open(track(path));
  Walk w(path, 5);
  w.walk(10000, w.lengthM);
  ok = guide().arrived;
  for (int i = 0; i < 1000; i++) w.stand({path.back().east + i * 15, path.back().north, 1000}, 50, -1);
  ok &= guide().arrived && !guide().off;
  Walk home(path, 5);
  home.walk(home.lengthM, home.lengthM - 900);
  check(ok && !guide().arrived && guide().backwards, "hike: after the arrival");
}

static void testLongHike() {
  bool ok = true;
  const Path paths[] = {oneWay(), loop(), outAndBack(), lollipop()};
  for (const int minutes : {2, 5, 10, 30}) {
    double worst = 0, sum = 0;
    int samples = 0, alerts = 0, missed = 0, turned = 0;
    for (const Path &path : paths) {
      for (int seed = 1; seed <= 5; seed++) {
        open(track(path));
        Walk w(path, 6, seed);
        double at = 0;
        const auto point = [&](const Spot &p) {
          for (int i = 0; i < 12; i++) w.stand(p, 0, -1);
          gpsSim.rest(minutes * 60);
          tick();
        };
        for (int i = 0; at < w.lengthM; i++, at += minutes * 60 * 4 / 3.6) {
          point(along(path, at));
          const double error = fabs(w.lengthM - at - guide().leftM);
          worst = std::max(worst, error);
          sum += error;
          samples++;
          alerts += guide().off;
          turned += guide().backwards;
          gpsSim.pass(minutes * 60);
          tick(minutes * 60 - 13);
        }
        const Spot last = along(path, w.lengthM / 2);
        open(track(path));
        point(last);
        point({last.east + 20, last.north, 1000});
        gpsSim.pass(minutes * 60);
        tick(minutes * 60);
        // Beside the route: a single position is enough.
        point({last.east + 3000, last.north + 3000, 1000});
        missed += !guide().off;
      }
    }
    printf("       a point every %2d min: distance left wrong by %4.0f m on average, %5.0f at most; %d false alerts\n",
           minutes, sum / samples, worst, alerts);
    ok &= !alerts && !missed && !turned && sum / samples < 250;
  }
  check(ok, "hike: long hike, one point from time to time");
}

static void testSilent() {
  open(track(oneWay()));
  uint32_t revision = hike::revision();
  const int written = storage::sim::written;
  for (int i = 0; i < 100; i++) tick(60);
  check(hike::revision() == revision && !guide().placed && !guide().sunset, "hike: GPS off, nothing invented");
  Walk w(oneWay(), 5);
  w.walk(0, 1000);
  gpsSim.lose();
  tick();
  const hike::Guide before = guide();
  revision = hike::revision();
  for (int i = 0; i < 3600; i++) {
    gpsSim.pass(1);
    tick();
  }
  gpsSim.status.power = gps::Power::Off;
  gpsSim.status.fix = {};
  gpsSim.status.fixAgeS = UINT32_MAX;
  gpsSim.revision++;
  tick();
  check(hike::revision() == revision && guide().doneM == before.doneM && guide().placed &&
            guide().positionAt == before.positionAt && before.positionAt,
        "hike: position lost, the last one stays with its time");
  printf("       %d sectors written for 1 km\n", storage::sim::written - written);
  hike::stopFollowing();
  tick();
  revision = hike::revision();
  gpsSim.locate(45, 5, 0, 4, 0);
  tick();
  check(hike::revision() == revision && !hike::busy() && guide().route == State::None, "hike: nothing followed");
}

// The whole chain: sentences of the module in a forest, engine, recording, then the hike.
static void testWithEngine() {
  const Path path = oneWay();
  int alerts = 0;
  double worst = 0, late = 0;
  for (int seed = 1; seed <= 3; seed++) {
    open(track(path));
    gps::Engine engine;
    Module module(kForest, seed);
    module.latitude0 = kLatitude;
    module.longitude0 = kLongitude;
    module.eastPerDegree = kEastPerDegree;
    Walker walker;
    const double total = length(path), speed = 3.2 / 3.6;
    uint32_t now = 5000;
    double at = -60 * speed;
    int64_t predicted = 0;
    engine.powered(true, now);
    for (; at < total; at += speed) {
      const Spot a = along(path, at), b = along(path, at + speed);
      walker = {a.east, a.north, a.altitude, atan2(b.east - a.east, b.north - a.north), at < 0 ? 0 : speed};
      const std::string s = module.burst(utc, walker);
      engine.feed(s.data(), s.size(), now += 1000);
      engine.tick(now);
      if (at < -30 * speed && at + speed >= -30 * speed) engine.start(now);
      gpsSim.status = engine.status();
      gpsSim.revision = engine.revision();
      tick();
      const hike::Guide g = guide();
      alerts += g.off;
      if (at > 0) worst = std::max(worst, fabs(total - at - g.leftM));
      if (at > total * 0.75 && !predicted) predicted = g.arrival;
    }
    late = std::max(late, fabs(predicted - utc) / 60.0);
    engine.stop(now);
    storage::remove(engine.file());
  }
  remove("sim/sd/tracks");
  printf("       forest, 3.2 km/h, recorded: distance left wrong by %.0f m at most, arrival by %.0f min 3 km before\n",
         worst, late);
  check(!alerts && worst < 150 && late < 12, "hike: with the GPS engine and a recording");
}

// ---------------------------------------------------------------- Times

static void testSunset() {
  // U.S. Naval Observatory, aa.usno.navy.mil (rise and set of the sun for one day).
  static const struct {
    const char *place;
    int year, month, day;
    double latitude, longitude;
    int hour, minute;
  } kKnown[] = {{"Paris", 2026, 6, 21, 48.8566, 2.3522, 21, 58},
                {"Paris", 2026, 12, 21, 48.8566, 2.3522, 16, 56},
                {"Paris", 2026, 12, 26, 48.8566, 2.3522, 16, 59},
                {"Chamonix, winter time", 2026, 3, 28, 45.9237, 6.8694, 18, 56},
                {"Chamonix, summer time", 2026, 3, 29, 45.9237, 6.8694, 19, 57},
                {"Brest, summer time", 2026, 10, 24, 48.3904, -4.4861, 19, 12},
                {"Brest, winter time", 2026, 10, 25, 48.3904, -4.4861, 18, 11},
                {"Perpignan", 2026, 8, 15, 42.6986, 2.8956, 20, 50},
                {"Strasbourg", 2027, 2, 10, 48.5734, 7.7521, 17, 42},
                {"Ajaccio", 2026, 9, 1, 41.9192, 8.7386, 19, 59},
                {"Calais", 2026, 5, 10, 50.9513, 1.8587, 21, 28}};
  int worst = 0;
  for (const auto &k : kKnown) {
    for (const int hour : {0, 12, 23}) {
      tm t = {};
      t.tm_year = k.year - 1900;
      t.tm_mon = k.month - 1;
      t.tm_mday = k.day;
      t.tm_hour = hour;
      t.tm_min = 30;
      t.tm_isdst = -1;
      const time_t set = hike::sunset(k.latitude, k.longitude, mktime(&t));
      tm local;
      localtime_r(&set, &local);
      const int seconds = (local.tm_hour * 60 + local.tm_min - k.hour * 60 - k.minute) * 60 + local.tm_sec;
      const int error = local.tm_mday == k.day ? std::max(abs(seconds) - 30, 0) : 86400;
      worst = std::max(worst, error);
      if (error > 60) printf("       %s: %02d:%02d\n", k.place, local.tm_hour, local.tm_min);
    }
  }
  printf("       %zu published sunsets: within %d s of the published minute\n", std::size(kKnown), worst);
  check(worst <= 60, "hike: sunset, against published values");
  const time_t summer = 1782036000, winter = 1797850800;  // 2026-06-21, 2026-12-21
  check(!hike::sunset(78.2232, 15.6267, summer) && !hike::sunset(78.2232, 15.6267, winter) &&
            !hike::sunset(90, 0, summer) && hike::sunset(78.2232, 15.6267, 1774000000),
        "hike: polar day and polar night");
}

static void testTimes() {
  const auto minutes = [](time_t a, int64_t b) { return (a - b) / 60.0; };
  const Path flat = trail(12000, [](double at) { return 0.8 * sin(at / 900); }, [](double) { return 0; });
  setClock(kChristmas);
  hike::setMargin(60);
  open(track(flat));
  Walk w(flat, 5);
  w.walk(0, 100);
  const double first = minutes(guide().arrival, utc);
  w.kmh = 3;
  w.walk(100, 9000);
  const double later = minutes(guide().arrival, utc), truth = 3000 / 3000.0 * 60;
  printf("       12 km: %.0f min at first; 3 km before the end, at 3 km/h, %.0f min instead of %.0f\n", first, later,
         truth);
  bool ok = fabs(first - 178.5) < 4 && fabs(later - truth) < 6;
  // The same with a recording that knows better.
  gpsSim.status.track.state = gps::Recording::Active;
  gpsSim.status.track.distanceM = 20000;
  gpsSim.status.track.movingS = 20000 * 1.2;
  for (int i = 0; i < 70; i++) w.stand(along(flat, 9000), 0, 9000);
  ok &= fabs(minutes(guide().arrival, utc) - 60) < 6;
  check(ok, "hike: arrival, at the pace so far");
  gpsSim.status.track = {};

  // Slopes: the rule of the walking associations, 10 km and 1000 m up: 3 h 20 + 1 h 15.
  const Path steep = trail(10000, [](double) { return 0.5; }, [](double) { return 0.1; });
  open(track(steep));
  Walk up(steep, 3);
  up.walk(0, 20);
  const double climb = minutes(guide().arrival, utc);
  hike::reverse();
  open(track(steep));
  printf("       10 km and 1000 m up: %.0f min, 275 by DIN 33466\n", climb);
  check(fabs(climb - 275) < 40, "hike: arrival on a slope");

  // The promise: walk on until turnBack, go back the same way, and be there `margin` before the sunset.
  double soonest = 1e9, latest = -1e9;
  ok = true;
  for (const Path &path : {oneWay(), steep}) {
    for (const double kmh : {2.5, 4.0}) {
      for (const int margin : {30, 60}) {
        setClock(kChristmas + 3 * 3600);  // 13:05 in France
        hike::setMargin(margin);
        open(track(path));
        Walk h(path, 5);
        h.kmh = kmh;
        double at = 0;
        while (at < h.lengthM - 50 && (!guide().turnBack || utc < guide().turnBack)) {
          h.stand(along(path, at), kmh, -1);
          at += kmh / 3.6;
        }
        ok &= at > 1000 && at < h.lengthM - 50;
        // On a slope, back at the pace of the rule, corrected by the pace measured on the way up.
        hike::Route route;
        route.points = hike::line();
        float ascent, descent;
        route.climb(at, ascent, descent);
        const double rule = 0.9 * at + 9 * descent + 4.5 * ascent, going = 0.9 * at + 9 * ascent + 4.5 * descent;
        const double returning = (utc - kChristmas - 3 * 3600) * rule / going;
        const double early = (guide().sunset - margin * 60 - (utc + returning)) / 60;
        soonest = std::min(soonest, early);
        latest = std::max(latest, early);
      }
    }
  }
  printf("       turning back at the time told: at the start %.0f to %.0f min before the time wanted\n", soonest,
         latest);
  check(ok && soonest > -10 && latest < 25, "hike: latest time to turn back");

  setClock(kChristmas + 6 * 3600);  // 16:05
  hike::setMargin(60);
  open(track(oneWay()));
  Walk late(oneWay(), 5);
  late.walk(5000, 5200);
  ok = guide().turnBack && guide().turnBack <= utc;
  hike::setMargin(0);
  const time_t none = guide().turnBack;
  hike::setMargin(120);
  ok &= guide().turnBack < none && guide().turnBack > none - 7300;
  check(ok, "hike: too late, and another margin");

  setClock(kChristmas);
  hike::setMargin(60);
  open(track(loop()));
  Walk early(loop(), 5);
  early.walk(0, 1000);
  ok = guide().loop && guide().arrival && !guide().turnBack;  // back at 13:00 by going on
  setClock(kChristmas + 4 * 3600);                            // 14:05: the loop takes 3 h, the sun sets at 17:00
  open(track(loop()));
  Walk hurry(loop(), 5);
  hurry.walk(0, 1000);
  ok &= guide().turnBack > utc && guide().turnBack < guide().sunset - 3600;
  hurry.walk(1000, 6000);
  ok &= !guide().turnBack;
  check(ok, "hike: on a loop, only when going on is too long");

  powerSim.clockValid = false;
  open(track(oneWay()));
  Walk lost(oneWay(), 5);
  lost.walk(0, 300);
  check(guide().placed && !guide().arrival && !guide().sunset && !guide().turnBack && !guide().positionAt,
        "hike: no clock, no times");
  gpsSim.utc = utc;
  gpsSim.revision++;
  lost.walk(300, 400);
  check(guide().arrival && guide().sunset, "hike: time of the satellites");
  powerSim.clockValid = true;
}

// ---------------------------------------------------------------- Restart

static void testRestart() {
  const Path path = outAndBack();
  hike::setMap("/maps/alps.mbtiles");
  hike::setMargin(90);
  open(track(path));
  Walk w(path, 5);
  const int written = storage::sim::written;
  w.walk(0, 7000);
  const int sectors = storage::sim::written - written;
  gpsSim.status.fix.valid = false;
  restart();
  bool ok = hike::mapFile() == "/maps/alps.mbtiles" && hike::marginMin() == 90 && guide().route == State::Loading &&
            guide().file == kRoute && finish() && guide().name == "Test" && hike::line().size() > 10;
  w.worst = 0;
  w.walk(7000, 7300);
  printf("       restart on the way back: distance left wrong by %.0f m at most; %d sectors written for 7 km\n",
         w.worst, sectors);
  check(ok && w.worst < 100 && sectors < 80, "hike: goes on after a restart");

  hike::reverse();
  tick();
  restart();
  ok = finish() && guide().reversed;
  hike::stopFollowing();
  tick();
  restart();
  check(ok && guide().route == State::None && hike::mapFile() == "/maps/alps.mbtiles", "hike: reversed, stopped");

  open(track(path));
  tick();
  std::string good;
  storage::read("/cache/hike.txt", good);
  std::mt19937 rng(9);
  ok = !good.empty();
  for (int i = 0; i < 300; i++) {
    std::string s = good.substr(0, i % 3 ? good.size() : rng() % good.size());
    for (int k = 0; k < i % 7 && !s.empty(); k++) s[rng() % s.size()] = rng();
    storage::write("/cache/hike.txt", s);
    restart();
    ok &= finish();
    w.stand(path[10], 4, -1);
    const int m = hike::marginMin();
    ok &= m >= 0 && m <= 120 && guide().doneM <= guide().totalM;
  }
  storage::remove("/cache/hike.txt");
  restart();
  check(ok && guide().route == State::None && hike::mapFile().empty() && hike::marginMin() == 60,
        "hike: damaged or missing settings");

  storage::sim::failing = true;
  hike::setMap("/maps/a.mbtiles");
  hike::follow(kRoute);
  ok = finish();
  tick();
  storage::sim::failing = false;
  hike::follow(kRoute);
  check(ok && finish() && guide().route == State::Ready && hike::mapFile() == "/maps/a.mbtiles",
        "hike: card removed, then back");
}

static void testLeaks() {
  const std::string file = track(loop());
  long before = 0;
  for (int i = 0; i < 101; i++) {
    open(file);
    gpsSim.locate(kLatitude, kLongitude, 1000, 4, 0);
    tick();
    hike::reverse();
    tick();
    if (i % 2) restart(), finish();
    hike::follow("/routes/missing.gpx");
    finish();
    hike::follow(kRoute);  // stopped while loading
    hike::stopFollowing();
    tick();
    if (!i) before = liveBlocks;
  }
  check(liveBlocks == before, "hike: no memory block lost after 100 routes");
}

void testHikeLogic() {
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  mkdir("sim/sd", 0755);
  storage::remove("/cache/hike.txt");
  const PowerSim power = powerSim;
  setClock(kChristmas);
  hike::begin();
  testFiles();
  testWrongFiles();
  testHugeFile();
  testOwnTrack();
  testWalks();
  testOffRoute();
  testJoining();
  testLongHike();
  testSilent();
  testWithEngine();
  testSunset();
  testTimes();
  testRestart();
  testLeaks();
  hike::stopFollowing();
  tick();
  storage::remove(kRoute);
  storage::remove("/cache/hike.txt");
  hike::begin();
  gpsSim = GpsSim();
  powerSim = power;
}
