// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// A whole hike in the "Hike" tab, with the map and the routes of make_hike.py, the real map reader and the real
// hike service. Only the GPS is a fake.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "apps/apps.h"
#include "core/app_manager.h"
#include "gps_sim.h"
#include "hal/rtc.h"
#include "hal/storage.h"
#include "hike/service.h"
#include "power_sim.h"
#include "sim.h"
#include "storage_sim.h"

using gps::Power;
using gps::Recording;

namespace {

constexpr double kLatitude = 45.924, kLongitude = 6.869;  // start of the route "lake"
constexpr double kNorthM = 111132, kEastM = 77600;        // one degree, here

// Middle of the buttons.
constexpr int kLeft = 140, kRight = 400, kButtons = 826;
constexpr int kTools = 490, kMinus = 524, kPlus = 436, kCentre = 348;
constexpr int kMapMiddle = 330, kNotice = 120;

void shot(const char *name) { gpsShot(name, "hike"); }
void openHike() {
  app_manager::open(apps::gps);
  run(1000);
}
void home() {
  homeFlag = true;
  run(300);
}
void tab(int index) { tap(67 + 135 * index, 918); }
void back() { tap(45, 130); }
void menu() { tap(kRight, kButtons); }
void row(int index, int height = 100) { tap(200, 176 + index * height + height / 2); }

// Length written next to the scale of the map.
std::string scale() {
  for (const char *length : {"50 m", "100 m", "200 m", "500 m", "1 km", "2 km", "5 km"})
    if (shows(length)) return length;
  return "";
}

int during(const std::function<void()> &what) {
  const int before = refreshes;
  what();
  return refreshes - before;
}

void pass(int seconds) {
  for (int i = 0; i < seconds; i++) {
    gpsSim.pass(1);
    powerSim.clock.tm_sec++;
    mktime(&powerSim.clock);
    run(1000);
  }
}
void stand(double latitude, double longitude, float speedKmh = 0, float courseDeg = 0) {
  gpsSim.status.satellitesUsed = 9;
  gpsSim.locate(latitude, longitude, 1284, speedKmh, courseDeg);
}
// One second and 1.2 m, `seconds` times.
void step(double eastM, double northM) {
  const gps::Fix &fix = gpsSim.status.fix;
  if (gpsSim.status.track.state == Recording::Active) gpsSim.walk(eastM, northM);
  stand(fix.latitude + northM / kNorthM, fix.longitude + eastM / kEastM, 4.3f, atan2(eastM, northM) * 180 / M_PI);
  pass(1);
}
void head(float degrees, int seconds) {
  for (int i = 0; i < seconds; i++) step(1.2 * sinf(degrees * M_PI / 180), 1.2 * cosf(degrees * M_PI / 180));
}
// Along the route from where it was left.
struct Follow {
  std::vector<hike::LinePoint> line;
  size_t next = 1;
  void walk(int seconds) {
    for (int i = 0; i < seconds && next < line.size(); i++) {
      const gps::Fix &fix = gpsSim.status.fix;
      double east = 0, north = 0, away = 0;
      for (; next < line.size(); next++) {
        east = (line[next].longitude - fix.longitude) * kEastM;
        north = (line[next].latitude - fix.latitude) * kNorthM;
        away = hypot(east, north);
        if (away > 1.2) break;
      }
      if (away > 0) step(east / away * 1.2, north / away * 1.2);
    }
  }
} walker;

void testNothing() {
  for (const char *folder : {"maps", "routes", "tracks"}) {  // left by a run that did not finish
    const std::string path = std::string("sim/sd/") + folder;
    rename((path + ".away").c_str(), path.c_str());
  }
  rename("sim/sd/maps", "sim/sd/maps.away");
  rename("sim/sd/routes", "sim/sd/routes.away");
  rename("sim/sd/tracks", "sim/sd/tracks.away");
  home();
  openHike();
  check(shows("The GPS is off"), "hike: without a map or a route, the app still opens on the position");
  check(during([] { tab(0); }) == 1 && shows("Map…") && shows("Route…") && shows("Turn on the GPS"),
        "hike: the tab opens in one refresh");
  shot("01-nothing");
  check(during([] { pass(600); }) <= 1, "hike: nothing at rest");
  tap(140, 640);
  check(shows("Choose a map") && shows("make_map.py"), "hike: a map can be chosen from the first page");
  back();
  check(shows("Turn on the GPS"), "hike: a list opened from the map goes back to the map");
  menu();
  check(shows("Nearby huts") && shows("1 h before sunset"), "hike: menu");
  shot("02-menu-empty");
  row(0);
  check(shows("/routes folder"), "hike: no route, what to copy and where");
  shot("03-no-route");
  back();
  row(1);
  check(shows("make_map.py") && shows("/maps"), "hike: no map, how to prepare one");
  shot("04-no-map");
  back();
  row(2);
  check(shows("Choose a map first"), "hike: no huts without a map");
  shot("05-no-huts");
  storage::sim::failing = true;
  back();
  row(1);
  check(shows("SD card cannot be read"), "hike: no SD card");
  storage::sim::failing = false;
  home();
  rename("sim/sd/maps.away", "sim/sd/maps");
  rename("sim/sd/routes.away", "sim/sd/routes");
  rename("sim/sd/tracks.away", "sim/sd/tracks");
}

void testChoices() {
  openHike();
  tab(0);
  menu();
  row(1);
  check(shows("damaged") && shows("valley"), "hike: list of maps");
  shot("06-maps");
  row(0);
  run(1000);
  check(shows("This map cannot be used"), "hike: damaged map, the reason is shown");
  shot("07-damaged-map");
  tap(270, kNotice);
  check(shows("Choose a map") && shows("in use"), "hike: touching the message opens the list");
  check(during([] {
          row(1);
          run(1000);
        }) == 1 &&
            shows("© IGN © OpenStreetMap") && shows("Turn on the GPS"),
        "hike: map chosen, shown in one refresh with its authors");
  shot("08-map-gps-off");
  menu();
  check(shows("refuges.info (CC BY-SA 2.0)"), "hike: the menu gives all the sources of the map");
  shot("09-menu-map");
  back();
  check(during([] { tap(270, kNotice); }) == 1 && gpsSim.status.power == Power::Starting && shows("Searching"),
        "hike: the GPS is turned on from the map");
  shot("10-searching");
  stand(kLatitude, kLongitude);
  const int found = during([] { pass(2); });
  printf("       position found: %d refreshes\n", found);
  check(found == 1 && !shows("Searching") && shows("200 m"), "hike: position found, the map goes there in one refresh");
  shot("11-position");
  check(during([] { pass(600); }) <= 1, "hike: standing still, nothing but the time leaving the bar");

  menu();
  row(0);
  check(shows("broken") && shows("lake"), "hike: list of routes");
  shot("12-routes");
  check(during([] { tap(486, 906); }) == 1 && shows("tour-du-mont-blanc-8"), "hike: the list goes on, in one refresh");
  shot("13-routes-next");
  tap(486, 210);
  row(0);
  run(2000);
  check(shows("This route cannot be used"), "hike: damaged route, the reason is shown");
  shot("14-broken-route");
  tap(270, kNotice);
  row(1);
  run(2000);
  check(shows("The route is") && !shows("Off route"), "hike: far from the route, not an alarm before joining it");
  shot("15-far-route");
  const std::string whole = scale();
  tap(kTools, kPlus);
  run(500);
  const std::string closer = scale();
  menu();
  row(0);
  row(1);
  run(2000);
  check(closer != whole && scale() == whole, "hike: the same route chosen again is shown whole again");
  menu();
  row(0);
  const int loading = during([] {
    row(2);
    run(2000);
  });
  printf("       route chosen: %d refreshes\n", loading);
  check(loading == 1 && shows("Distance left") && shows("Ascent left") && hike::guide().name == "Tour of the lake",
        "hike: route followed");
  shot("16-route");
}

void testGestures() {
  int moves = 0;
  const int zooms = during([] {
    for (const int y : {kPlus, kPlus, kMinus, kMinus, kMinus, kMinus}) {
      tap(kTools, y);
      run(500);
    }
  });
  check(zooms == 4, "hike: one refresh per zoom, none at the limit");
  shot("17-zoom-out");
  tap(kTools, kPlus);
  run(500);
  const std::pair<int, int> sides[] = {{40, kMapMiddle}, {500, 200}, {270, 110}, {270, 550}};
  for (const auto &side : sides)
    moves += during([&] {
      tap(side.first, side.second);
      run(500);
    });
  check(moves == 4, "hike: each side moves the map, in one refresh");
  int careful = qualityRequests;
  tap(40, kMapMiddle);
  run(500);
  tap(500, 200);
  run(500);
  check(qualityRequests == careful + 2, "hike: another map picture, the ghosts of the last one are removed");
  check(during([] { tap(270, kMapMiddle); }) == 0, "hike: touching the middle does nothing");
  tap(40, kMapMiddle);
  run(500);
  shot("18-moved");
  check(during([] {
          tap(kTools, kCentre);
          run(500);
        }) == 1,
        "hike: back to the position, in one refresh");
  check(during([] {
          drag(300, 300, 180, 380);
          run(500);
        }) == 1,
        "hike: the finger moves the map too, in one refresh");
  shot("18b-dragged");
  tap(kTools, kCentre);
  run(500);
  check(during([] {
          tap(kTools, kPlus, 100, 0);
          tap(kTools, kMinus, 100, 500);
        }) <= 2,
        "hike: two quick gestures");
  // The panel takes half a second: the GPS has often moved on when the finger is seen up.
  for (const int y : {kPlus, kMinus}) {  // from now on, the map is in memory
    tap(kTools, y);
    run(500);
  }
  check(during([] {
          tap(kTools, kPlus, 100, 30);
          stand(kLatitude, kLongitude);
          gpsSim.status.fix.altitudeM += 1;
          run(500);
        }) == 1,
        "hike: a gesture and a new altitude, a single refresh");
  stand(kLatitude, kLongitude);
  tap(kTools, kMinus);
  run(500);
}

void testWalk() {
  gpsSim.startResult = gps::Result::NoCard;
  tap(kLeft, kButtons);
  check(shows("Not recording"), "hike: recording refused, the reason is shown");
  shot("19a-not-recording");
  gpsSim.startResult = gps::Result::Ok;
  tab(1);
  tab(0);
  check(!shows("Not recording"), "hike: the refusal is forgotten in another tab");
  gpsSim.startResult = gps::Result::NoCard;
  tap(kLeft, kButtons);
  gpsSim.startResult = gps::Result::Ok;
  tap(270, kNotice);
  check(!shows("Not recording"), "hike: touching the message closes it");
  check(
      during([] { tap(kLeft, kButtons); }) == 1 && gpsSim.status.track.state == Recording::Active && shows("Recording"),
      "hike: recording started from the map, in one refresh");
  walker.line = hike::line();
  walker.next = 1;
  const int careful = qualityRequests;
  const int looked = during([] { walker.walk(55); });
  check(qualityRequests == careful, "hike: the position moves on the map without a flash of the whole screen");
  walker.walk(10);
  const int left = during([] { walker.walk(600); });
  printf("       walking: %d refreshes in 55 s after a touch, then %d in 10 min\n", looked, left);
  check(looked <= 3 && left >= 5 && left <= 11, "hike: walking, every 20 s when used, every minute afterwards");
  tap(270, kMapMiddle);
  shot("19-walking");
  const char *const kOther = "/tracks/2026-12-24_0900.gpx";
  const std::string recorded = gpsSim.status.track.file;
  storage::write(recorded, "x");
  storage::write(kOther, "x");
  menu();
  row(0);
  bool other = false, current = false;
  for (int page = 0; page < 4; page++) {
    other |= shows("24 Dec 2026 at 09:00");
    current |= shows("25 Dec 2026 at 14:05");
    tap(486, 906);
  }
  check(other && !current, "hike: recorded tracks can be followed, except the current one");
  storage::remove(recorded);
  storage::remove(kOther);
  back();
  back();
  run(500);
  const hike::Guide g = hike::guide();
  check(g.joined && !g.off && g.doneM > 600 && g.sunset && g.arrival, "hike: along the route");
  tap(kLeft, kButtons);
  check(shows("Pause") && shows("Stop"), "hike: the recording button opens the track");
  tab(0);
  tap(kTools, kPlus);
  run(500);
  shot("20-walking-close");
  walker.walk(300);
  shot("21-walking-followed");

  int refreshed = during([] { head(45, 240); });
  check(shows("Off route") && shows("The route is"), "hike: off the route, said with the way back");
  printf("       leaving the route: %d refreshes in 4 min\n", refreshed);
  shot("22-off-route");
  home();
  check(shows("Off route"), "hike: off the route, on the home screen");
  shot("23-home");
  openHike();
  check(shows("Off route"), "hike: the app opens again on the map");
  head(225, 260);
  check(!shows("Off route"), "hike: back on the route");

  // The end of the day.
  const tm noon = powerSim.clock;
  powerSim.clock.tm_hour = 16;
  powerSim.clock.tm_min = 40;
  walker.walk(130);
  shot("24-late");
  powerSim.clock = noon;
  walker.walk(70);
}

void testLost() {
  gpsSim.lose();
  check(during([] { pass(50); }) <= 1 && !shows("Last position"), "hike: a short loss says nothing");
  pass(80);
  check(shows("Last position at"), "hike: signal lost, last position with its time");
  shot("25-lost");
  check(during([] { pass(900); }) <= 1, "hike: signal lost, no refresh");
  gpsSim.status.power = Power::Missing;
  pass(1);
  check(shows("does not answer"), "hike: silent GPS");
  gpsSim.status.track.error = "Cannot write to the SD card";
  pass(1);
  check(shows("Nothing is being saved"), "hike: recording in trouble");
  shot("26-not-saving");
  gpsSim.status.track.error = nullptr;
  walker.walk(5);

  // Long hike: one point every five minutes.
  gps::setInterval(5);
  gpsSim.rest(290);
  pass(290);
  check(powerSim.touchAsleep && shows("Press the side button"), "hike: long hike, the touch screen sleeps");
  const int points = during([] {
    for (int i = 0; i < 12; i++) {
      gpsSim.status.power = Power::Starting;
      pass(5);
      gpsSim.status.power = Power::On;
      pass(20);
      const auto &p = walker.line[std::min(walker.next += 12, walker.line.size() - 1)];
      stand(p.latitude, p.longitude);
      pass(1);
      gpsSim.rest(274);
      pass(274);
    }
  });
  printf("       long hike: %d refreshes for 12 points in 1 h\n", points);
  check(points <= 14, "hike: long hike, one refresh per point");
  shot("27-long-hike");
  const int before = refreshes;
  tap(kTools, kPlus);
  check(refreshes == before, "hike: touch screen asleep, a touch does nothing");
  sideFlag = true;
  run(300);
  check(!powerSim.touchAsleep && shows("Menu"), "hike: the side button wakes the touch screen, on the same page");
  gps::setInterval(0);
}

void testHuts() {
  stand(kLatitude, kLongitude);
  pass(1);
  menu();
  shot("28-menu-route");
  const int margin = hike::marginMin();
  row(6);
  check(hike::marginMin() != margin && shows("before sunset"), "hike: margin before sunset");
  row(4);
  check(shows("Refuge de Bellachat") && shows("2152 m") && shows("km west"), "hike: huts, distance and direction");
  shot("29-huts");
  check(!shows("Fontaine"), "hike: water apart from the huts");
  row(0, 156);
  run(500);
  check(shows("Cabane du Berger") && !shows("Nearby huts"), "hike: hut shown on the map");
  shot("30-hut-on-map");
  tap(kTools, kCentre);
  run(500);
  check(!shows("Cabane du Berger"), "hike: back to the position");
  menu();
  row(5);
  check(shows("Fontaine du Fori"), "hike: water points");
  shot("31-water");
  back();
  row(1);
  run(500);
  check(hike::guide().reversed && shows("Distance left"), "hike: route reversed, back on the map");
  shot("32-reversed");
  menu();
  row(2);
  run(500);
  check(hike::guide().route == hike::State::None && shows("Walked"), "hike: route no longer followed");
  shot("33-map-recording");
}

void testCard() {
  storage::sim::failing = true;
  tap(40, 200);
  run(500);
  tap(40, 200);
  run(500);
  shot("34-card-removed");
  check(shows("Menu"), "hike: card removed while the map is shown");
  menu();
  row(1);
  back();
  back();
  run(500);
  storage::sim::failing = false;
  tap(kTools, kCentre);
  run(500);
  shot("35-card-back");
  hike::setMap("");
  hike::follow("/routes/lake.gpx");
  pass(3);
  tap(kTools, kMinus);
  run(500);
  shot("36-route-without-map");
  check(shows("No map"), "hike: route alone, on white");
  tap(270, kNotice);
  check(shows("Choose a map"), "hike: touching \"No map\" opens the list");
  back();
}

void testEnds() {
  hike::setMap("/maps/valley.mbtiles");
  hike::follow("/routes/lake.gpx");
  stand(kLatitude, kLongitude);
  pass(3);
  walker.line = hike::line();
  std::reverse(walker.line.begin(), walker.line.end());
  walker.next = 1;
  walker.walk(500);
  check(shows("Walking backwards?"), "hike: route walked from its end, proposes to reverse it");
  shot("37-backwards");
  tap(270, kNotice);
  run(500);
  check(hike::guide().reversed && !shows("backwards"), "hike: reversed from the message");
  walker.next = walker.line.size() - 10;
  stand(walker.line[walker.next].latitude, walker.line[walker.next].longitude);
  walker.walk(900);
  pass(60);
  check(shows("You have arrived"), "hike: arrival");
  check(shows("Done") && !shows("Turn back by"), "hike: end of a loop, no time to turn back");
  shot("38-arrived");

  const gps::Track track = gpsSim.status.track;
  gpsSim.status.track = {};
  gpsSim.status.track.error = "No SD card after a restart";
  gpsSim.status.track.file = "/tracks/2026-12-25_1405.gpx";
  pass(2);
  check(shows("The recording has stopped"), "hike: recording not resumed after a restart");
  shot("39-not-resumed");
  tap(270, kNotice);
  run(500);
  check(shows("New recording"), "hike: its message opens the Track tab");
  gpsSim.status.track = track;
  tab(0);
}

void testLeaks() {
  hike::setMap("/maps/valley.mbtiles");
  const auto cycle = [] {
    openHike();
    tap(kTools, kPlus, 60, 100);
    tap(40, 200, 60, 100);
    menu();
    row(4);
    tap(200, 250, 60, 100);
    tab(1);
    tab(0);
    home();
  };
  cycle();
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 50; i++) cycle();
  check(shows("Reader") && liveBlocks == blocks, "hike: no block lost after 50 openings/closings");
}

}  // namespace

void testHike() {
  setenv("TZ", rtc::kTimezone, 1);
  tzset();
  powerSim.clock = {};
  powerSim.clock.tm_year = 126;
  powerSim.clock.tm_mon = 11;
  powerSim.clock.tm_mday = 25;
  powerSim.clock.tm_hour = 11;
  powerSim.clock.tm_min = 5;
  powerSim.clockValid = true;
  gpsSim = {};
  hike::setMap("");
  hike::stopFollowing();
  testNothing();
  testChoices();
  testGestures();
  testWalk();
  testLost();
  testHuts();
  testCard();
  testEnds();
  testLeaks();
  gps::turnOff();
  hike::setMap("");
  hike::stopFollowing();
  run(100);
  powerSim.clockValid = false;
}
