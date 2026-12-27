// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>

#include "apps/apps.h"
#include "core/app_manager.h"
#include "gps_sim.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "hal/rtc.h"
#include "mesh/service.h"
#include "mesh_sim.h"
#include "power_sim.h"
#include "sim.h"

using gps::Power;
using gps::Recording;

namespace {

// Middle of the buttons at the bottom of the pages with tabs, and of the pages without.
constexpr int kLast = 822, kAbove = 730, kFoot = 906, kFootAbove = 814, kFootHigh = 722, kFootTop = 630;
constexpr int kLeft = 140, kRight = 400;
constexpr int kChoice = 222;  // first recording mode, 92 px between two

void openGps() { tap(400, 600); }
void tabTrack() { tap(202, 918); }
void tabPosition() { tap(337, 918); }
void tabTime() { tap(472, 918); }
void back() { tap(45, 130); }
void home() {
  homeFlag = true;
  run(300);
}

// Time goes by for the interface, the GPS and the clock.
void pass(int seconds) {
  for (int i = 0; i < seconds; i++) {
    gpsSim.pass(1);
    powerSim.clock.tm_sec++;
    mktime(&powerSim.clock);
    run(1000);
  }
}
// Same, one step per second of a walk to the north-east with a few bends.
void walk(int seconds, float speedKmh = 4.2f) {
  static int step = 0;
  for (int i = 0; i < seconds; i++) {
    const float course = 0.8f + sinf(step++ / 90.f), metres = speedKmh / 3.6f;
    gpsSim.walk(metres * sinf(course), metres * cosf(course));
    gps::Fix &fix = gpsSim.status.fix;
    fix.latitude += metres * cosf(course) / 111320;
    fix.longitude += metres * sinf(course) / 78000;
    fix.speedKmh = speedKmh + (step % 5) / 10.f;
    fix.courseDeg = course * 57.3f;
    fix.hasCourse = true;
    pass(1);
  }
}
int during(int seconds, void (*what)(int)) {
  const int before = refreshes;
  what(seconds);
  return refreshes - before;
}
void still(int seconds) { pass(seconds); }
void walking(int seconds) { walk(seconds); }

// A day of walking, without waiting for it.
void drawHike(float length) {
  gpsSim.shape.clear();
  gpsSim.status.track.file = "/tracks/2026-12-25_1405.gpx";
  for (int i = 0; i <= 600; i++) {
    const float a = i / 600.f * 5.2f, r = length / 5 * (1 + 0.25f * sinf(3 * a) + 0.05f * sinf(17 * a));
    const float east = r * sinf(a), north = r * (1 - cosf(a));
    gpsSim.shape.push_back({east, north, i == 0});
  }
}

// Every visible label must fit in the screen and not overlap another one.
void collect(lv_obj_t *o, std::vector<lv_obj_t *> &out) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (lv_obj_check_type(o, &lv_label_class) && *lv_label_get_text(o)) out.push_back(o);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) collect(lv_obj_get_child(o, i), out);
}
bool tidy() {
  std::vector<lv_obj_t *> labels;
  collect(lv_scr_act(), labels);
  bool ok = true;
  const auto areaOf = [](lv_obj_t *l) {
    lv_area_t a = l->coords;
    lv_point_t size;
    lv_txt_get_size(
        &size, lv_label_get_text(l), lv_obj_get_style_text_font(l, 0), 0, lv_obj_get_style_text_line_space(l, 0),
        lv_label_get_long_mode(l) == LV_LABEL_LONG_WRAP ? lv_obj_get_width(l) : LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x < lv_area_get_width(&a)) {
      if (lv_obj_get_style_text_align(l, 0) == LV_TEXT_ALIGN_CENTER) a.x1 += (lv_area_get_width(&a) - size.x) / 2;
      a.x2 = a.x1 + size.x - 1;
    }
    return a;
  };
  for (size_t i = 0; i < labels.size(); i++) {
    const lv_area_t a = areaOf(labels[i]);
    if (a.x1 < 0 || a.x2 >= 540 || a.y2 >= 960)
      ok = false, printf("       outside: \"%s\"\n", lv_label_get_text(labels[i]));
    lv_obj_t *box = lv_obj_get_parent(labels[i]);
    if (a.x1 < box->coords.x1 || a.x2 > box->coords.x2)
      ok = false, printf("       cut: \"%s\"\n", lv_label_get_text(labels[i]));
    if (lv_label_get_long_mode(labels[i]) == LV_LABEL_LONG_DOT && strstr(lv_label_get_text(labels[i]), "..."))
      ok = false, printf("       shortened: \"%s\"\n", lv_label_get_text(labels[i]));
    for (size_t j = 0; j < i; j++) {
      const lv_area_t b = areaOf(labels[j]);
      lv_area_t both;
      if (_lv_area_intersect(&both, &a, &b) && lv_area_get_width(&both) > 1 && lv_area_get_height(&both) > 12)
        ok = false,
        printf("       overlap: \"%s\" and \"%s\"\n", lv_label_get_text(labels[i]), lv_label_get_text(labels[j]));
    }
  }
  return ok;
}
// Capture, with this check on every screen.
void shot(const char *name, const char *app = "gps") {
  save((std::string(app) + "-" + name).c_str());
  check(tidy(), (std::string(app) + ": nothing cut or overlapping, " + name).c_str());
}

void testPosition() {
  home();
  save("gps-01-home");
  check(shows("GPS") && shows("Settings") && !shows("Recording"), "gps: fifth tile on the home screen");
  openGps();
  check(shows("The GPS is off") && gpsSim.calls == 0, "gps: opening the app turns nothing on");
  shot("02-off");
  check(during(3600, still) <= 1, "gps: off, no refresh for an hour, apart from the time leaving the bar");
  int before = refreshes;
  tap(270, kLast);
  check(gpsSim.status.power == Power::Starting && shows("Searching") && refreshes == before + 1,
        "gps: turned on by the button, in one refresh");
  shot("03-starting");
  tap(270, kLast);
  check(gpsSim.status.power == Power::Starting, "gps: double tap on Turn on the GPS, not turned off");
  gpsSim.status.power = Power::On;
  gpsSim.status.satellitesSeen = 3;
  gpsSim.status.bestSignalDb = 27;
  pass(70);
  check(shows("1 min") && shows("fair"), "gps: search, elapsed time and signal");
  shot("04-search");
  const int searching = during(600, still);
  check(searching <= 7, "gps: search of ten minutes, a few refreshes");
  printf("       %d refreshes in 10 min of search\n", searching);
  gpsSim.status.satellitesSeen = gpsSim.status.bestSignalDb = 0;
  pass(61);
  check(shows("Nothing is heard"), "gps: nothing heard, explained");
  shot("05-search-indoors");
  gpsSim.status.power = Power::Missing;
  pass(1);
  check(shows("does not answer"), "gps: silent module, reported at once");
  shot("06-missing");

  before = refreshes;
  gpsSim.status.satellitesUsed = 9;
  gpsSim.status.satellitesSeen = 14;
  gpsSim.locate(45.832619, 6.865178, 1284.4f, 0, 0);
  pass(1);
  check(shows("45.83262°") && shows("6.86518°") && shows("1284") && refreshes == before + 1,
        "gps: position shown as soon as it is known");
  check(shows("not moving") && shows("about 5 m"), "gps: no heading at rest, accuracy in metres");
  shot("07-position");
  tap(270, 400);
  before = refreshes;
  for (int i = 0; i < 300; i++) {
    gpsSim.status.fix.latitude = 45.832619 + (i % 7 - 3) * 0.00002;
    gpsSim.status.fix.altitudeM = 1284.4f + (i % 5 - 2) * 0.5f;
    gpsSim.status.satellitesUsed = 7 + i % 4;
    pass(1);
  }
  check(refreshes == before, "gps: position noise at rest redraws nothing");
  tap(270, 400);
  check(refreshes == before + 1 && shows("10 satellites"), "gps: a touch brings the rest up to date");
  gpsSim.status.fix = {true, 45.832619, 6.865178, true, 1284.4f, 4.2f, true, 47, 0.9f};
  const int looked = during(50, walking), left = (pass(20), during(600, walking));
  check(looked >= 4 && looked <= 5 && left <= 11, "gps: walking, every 10 s when used, every minute afterwards");
  printf("       walking: %d refreshes in 50 s after a touch, then %d in 10 min\n", looked, left);
  shot("08-walking");
  gpsSim.lose();
  tap(270, 400);
  check(shows("Signal lost") && shows("received at") && shows("45.8"),
        "gps: signal lost, last position kept with its time");
  shot("09-lost");
  check(during(1800, still) <= 1, "gps: signal lost, no refresh for half an hour");
}

void testTrack() {
  gpsSim.status.satellitesUsed = 9;
  gpsSim.locate(45.832619, 6.865178, 1284.4f, 0, 0);
  tabTrack();
  check(shows("Record a track") && shows("mode: continuous"), "gps: track, explanation");
  shot("10-track-intro");
  gpsSim.startResult = gps::Result::NoCard;
  tap(270, kLast);
  check(shows(gps::describe(gps::Result::NoCard)), "gps: no SD card, the reason is shown");
  shot("11-no-card");
  gpsSim.startResult = gps::Result::Ok;
  int before = refreshes;
  tap(270, kLast);
  check(gpsSim.status.track.state == Recording::Active && shows("Recording") && refreshes == before + 1,
        "gps: recording started, in one refresh");
  shot("12-started");
  walk(900);
  gpsSim.status.track.ascentM = 46;
  tap(270, 300);
  check(shows("1.05") && shows("0:15") && shows("south-west"), "gps: distance, duration and way back");
  shot("13-recording");
  const int looked = during(50, walking), left = (pass(20), during(600, walking));
  check(looked <= 5 && left <= 11, "gps: recording, every 10 s when used, every minute afterwards");
  printf("       recording: %d refreshes in 50 s after a touch, then %d in 10 min\n", looked, left);
  home();
  check(shows("Recording 1."), "gps: the home screen shows the recording");
  save("gps-14-home-recording");
  before = refreshes;
  walk(1800);
  check(refreshes - before <= 13, "gps: home screen, few refreshes while recording");
  printf("       home: %d refreshes in 30 min of recording\n", refreshes - before);
  openGps();
  check(shows("Pause"), "gps: reopened on the track being recorded");
  tap(kLeft, kLast);
  check(gpsSim.status.track.state == Recording::Paused && shows("Paused") && shows("Resume"), "gps: paused");
  shot("15-paused");
  check(during(600, still) <= 1, "gps: paused, no refresh");
  tap(kLeft, kLast);
  check(gpsSim.status.track.state == Recording::Active, "gps: resumed");
  gpsSim.status.track.error = "Cannot write to the SD card";
  pass(1);
  check(shows("nothing is being saved"), "gps: recording error, reported at once");
  shot("16-error");
  home();
  check(shows("Not saving"), "gps: error on the home screen");
  openGps();
  gpsSim.status.track.error = nullptr;
  tap(kRight, kLast);
  check(shows("is saved on the SD card") && gpsSim.status.track.state == Recording::Active,
        "gps: stopping asks for confirmation");
  shot("17-stop");
  tap(270, kFoot);
  check(shows("Pause") && gpsSim.status.track.state == Recording::Active, "gps: recording kept");
  tabPosition();
  tap(270, kLast);
  check(shows("Stop recording?") && gpsSim.status.power == Power::On,
        "gps: turning off the GPS asks too while recording");
  tap(270, kFootHigh);
  check(shows("Track saved") && shows("/tracks/2026-12-25_1405.gpx") && gpsSim.status.power == Power::On,
        "gps: stopped, the file is named");
  shot("18-saved");
  tap(kLeft, kLast);
  tap(kLeft, kLast, 100, 600);
  check(gpsSim.status.track.state == Recording::Active, "gps: double tap on New recording, not paused");
  walk(5);
  tap(kRight, kLast);
  tap(kRight, kLast, 100, 600);
  check(shows("Stop recording?") && gpsSim.status.track.state == Recording::Active,
        "gps: double tap on Stop, still recording");
  tap(270, kFootTop);
  check(shows("Track saved") && gpsSim.status.power == Power::Off, "gps: stopped and turned off");

  gpsSim.status.track = {};
  gpsSim.status.track.error = "No SD card after a restart";
  gpsSim.status.track.file = "/tracks/2026-12-25_1405.gpx";
  home();
  check(shows("Not recording"), "gps: recording not resumed after a restart, on the home screen");
  openGps();
  tabTrack();
  check(shows("No SD card after a restart") && shows("/tracks/2026-12-25_1405.gpx") && shows("New recording") &&
            !shows("Distance"),
        "gps: recording not resumed after a restart, said with its file");
  shot("18b-not-resumed");
  tap(270, kLast);
  check(shows("Pause") && !shows("after a restart"), "gps: and a new one can start");
  run(1500);
  tap(kRight, kLast);
  tap(270, kFootTop);

  // Power-off and radio while recording.
  gps::start();
  app_manager::open(apps::powerOff);
  run(200);
  check(shows("saved and stopped"), "gps: powering off while recording is explained");
  shot("19-power-off");
  app_manager::open(apps::radioPower);
  run(200);
  check(shows("goes on by itself after the restart"), "gps: changing the radio while recording is explained");
  shot("20-radio");
  const int hours = power::autoOffHours();
  power::setAutoOffHours(8);
  app_manager::open(apps::settings);
  run(200);
  check(shows("paused (GPS)"), "gps: auto off is shown as paused while the GPS is on");
  shot("20b-settings");
  power::setAutoOffHours(hours);
  app_manager::open(apps::gps);
  run(200);
}

void testLongHike() {
  gpsSim.status.fix.valid = false;
  tabTrack();
  gpsSim.locate(45.832619, 6.865178, 1284.4f, 0, 0);
  tap(270, kAbove);
  check(shows("Recording mode") && !shows("radio is on"), "gps: long hike setting");
  shot("21-interval");
  gpsSim.shared = true;
  pass(1);
  check(shows("radio is on"), "gps: radio on, little battery saved");
  shot("22-interval-radio");
  tap(270, kChoice + 2 * 92);
  check(gpsSim.status.intervalMin == 5 && shows("mode: every 5 min") && shows("radio is on"),
        "gps: a point every 5 minutes, back to the track");
  tap(270, kAbove);
  tap(270, kChoice + 4 * 92);
  check(gpsSim.status.intervalMin == 30 && shows("mode: every 30 min"), "gps: up to a point every 30 minutes");
  tap(270, kAbove);
  tap(270, kChoice + 2 * 92);
  gpsSim.shared = false;
  gpsSim.walk(180, 240);
  gpsSim.rest(272);
  tap(270, 300);
  char expected[40];
  tm next = powerSim.clock;
  next.tm_sec += 272;
  mktime(&next);
  strftime(expected, sizeof expected, "next point at %H:%M", &next);
  check(shows(expected), "gps: resting, time of the next point");
  shot("23-resting");
  const int resting = during(270, still);
  check(resting == 1 && powerSim.touchAsleep && shows("Press the side button"),
        "gps: resting, one refresh to say that the touch screen sleeps");
  shot("23b-touch-asleep");
  // Hours of hike, nobody touching the screen.
  int before = refreshes;
  for (int i = 0; i < 24; i++) {
    gpsSim.status.power = Power::Starting;
    pass(5);
    gpsSim.status.power = Power::On;
    gpsSim.status.satellitesSeen = 8;
    pass(20);
    gpsSim.locate(45.83 + i / 500., 6.87, 1284.4f + i, 3, 0);
    gpsSim.walk(120.f * sinf(i / 4.f), 200);
    pass(1);
    gpsSim.rest(274);
    pass(274);
  }
  check(refreshes - before <= 25, "gps: long hike, one refresh per point");
  printf("       long hike: %d refreshes for 24 points in 2 h\n", refreshes - before);
  gpsSim.status.missedPoints = 3;
  check(powerSim.touchAsleep, "gps: touch screen asleep during the whole hike");
  before = refreshes;
  tap(270, kLast);
  check(refreshes == before && !shows("Stop recording?"), "gps: touch screen asleep, a touch does nothing");
  homeFlag = true;
  run(300);
  check(!powerSim.touchAsleep && !shows("Press the side button") && shows("Back to the start"),
        "gps: the side button wakes the touch screen, without leaving the page");
  check(shows("3 missed"), "gps: missed points counted");
  shot("24-long-hike");
  tabPosition();
  check(shows("Resting") && shows("Position received at"), "gps: resting, position with its time");
  shot("25-position-resting");
  tap(kLeft, kLast);
  check(gpsSim.status.power == Power::Starting && !shows("Locate now"),
        "gps: resting, a position can be asked for at once");
  gpsSim.rest(274);
  pass(1);
  check(shows("Locate now"), "gps: resting again");
  tabTrack();
  tap(kLeft, kLast);
  check(shows("Paused") && gpsSim.status.power == Power::Resting && !shows("next point"),
        "gps: long hike paused, no next point announced");
  tabPosition();
  check(shows("recording paused") && !shows("next point"), "gps: position while paused");
  shot("25b-position-paused");
  tabTrack();
  run(1500);
  tap(kLeft, kLast);
  check(gpsSim.status.track.state == Recording::Active && gpsSim.status.power == Power::Starting,
        "gps: long hike resumed");
  gpsSim.rest(274);
  pass(2);
  tap(kRight, kLast);
  check(shows("Stop recording?") && !shows("keep the GPS on"), "gps: stopping while resting, the GPS is already off");
  shot("25c-stop-resting");
  tap(270, kFoot);
  powerSim.clockValid = false;
  tabTrack();
  gpsSim.rest(20 * 60);
  pass(1);
  tap(270, 300);
  check(shows("a point within 20 min"), "gps: resting without a clock, minutes left");
  shot("25d-no-clock");
  powerSim.clockValid = true;
  tap(270, kAbove);
  tap(270, kChoice);
}

void testTime() {
  gps::turnOff();
  gpsSim.status.intervalMin = 0;
  powerSim.clock = {};
  powerSim.clock.tm_year = 126;
  powerSim.clock.tm_mon = 11;
  powerSim.clock.tm_mday = 25;
  powerSim.clock.tm_hour = 14;
  powerSim.clock.tm_min = 5;
  powerSim.clock.tm_sec = 10;
  const time_t device = mktime(&powerSim.clock);
  tabTime();
  check(shows("Turn on the GPS") && shows("14:05") && shows("not received"), "gps: time, GPS off");
  shot("26-time-off");
  tap(270, kLast);
  check(gpsSim.status.power == Power::Starting && shows("Synchronize"), "gps: turned on from the time page");
  tap(270, kLast);
  check(mktime(&powerSim.clock) == device, "gps: no synchronization without a reliable time");
  shot("27-time-waiting");
  gpsSim.utc = mktime(&powerSim.clock) + 134;
  pass(1);
  check(shows("2 min 14 s slow"), "gps: difference between the two clocks");
  shot("28-time");
  tap(270, 300);
  int before = refreshes;
  gpsSim.utc++;
  run(1000);
  gpsSim.utc--;
  run(1000);
  check(refreshes == before, "gps: one second of jitter redraws nothing");
  const int minutes = during(3600, still);
  printf("       time page: %d refreshes in an hour\n", minutes);
  check(minutes <= 8 && shows("touch to show"), "gps: time page left open, the times disappear after five minutes");
  tap(270, 300);
  check(shows("15:0"), "gps: a touch shows the times again");
  before = refreshes;
  tap(270, kLast);
  check(shows("on time") && shows("was set") && labs(mktime(&powerSim.clock) - gpsSim.utc) <= 1 &&
            refreshes == before + 1,
        "gps: synchronized, in one refresh");
  shot("29-time-done");
  powerSim.clockValid = false;
  tabTrack();
  tabTime();
  check(shows("not set"), "gps: clock never set");
  shot("30-time-unset");
  powerSim.clockValid = true;
}

void testSend() {
  using namespace messaging;
  tabPosition();
  gpsSim.status.satellitesUsed = 9;
  gpsSim.locate(45.832619, 6.865178, 1284.4f, 0, 0);
  pass(1);
  hal::setRadio(false);
  tap(270, kAbove);
  check(shows("The radio is off"), "gps: sending, radio off");
  shot("31-send-radio-off");
  tap(270, kFoot);
  check(shows("Turn on the radio?"), "gps: shortcut to the radio setting");
  hal::setRadio(true);
  app_manager::open(apps::gps);
  run(200);
  setTransmit(false);
  tap(270, kAbove);
  check(shows("Transmission is not allowed") && shows("Open MeshCore"), "gps: sending, transmission not allowed");
  shot("32-send-forbidden");
  setTransmit(true);
  pass(1);
  check(shows("Public") && shows("read by everyone"), "gps: conversations offered once allowed");
  shot("33-recipients");
  back();
  check(shows("Position found"), "gps: back to the position");

  Device friendly("Alice du refuge de la Croix 1234");
  ether.hears = [](int, int) { return true; };
  friendly.node.announce();
  run(6000);
  me().node.announce();
  run(8000);
  tap(270, kAbove);
  int row = 0;
  std::vector<Conversation> all = conversations();
  while (row < static_cast<int>(all.size()) && strcmp(all[row].name, "Alice du refuge de la Croix 1234") != 0 &&
         strncmp(all[row].name, "Alice du", 8) != 0)
    row++;
  const size_t sentBefore = me().sentAt.size();
  tap(200, 176 + 54 + 108 * row);
  check(shows("Only Alice du") && shows("45.83262, 6.86518 (my position at 15:0") && me().sentAt.size() == sentBefore,
        "gps: exact text shown before sending, nothing sent yet");
  shot("34-message");
  tap(270, kFootAbove);
  check(shows("Sending"), "gps: sending");
  run(15000);
  check(shows("Delivered"), "gps: delivery shown");
  shot("35-delivered");
  const std::vector<Message> received = friendly.node.messages(conversationNamed(friendly.node, status().name));
  check(!received.empty() && strstr(received.back().text, "45.83262, 6.86518 (my position at 15:0"),
        "gps: the text received is the one shown");
  int before = refreshes;
  run(60000);
  check(refreshes == before, "gps: result, no refresh at rest");
  tap(270, kFoot);
  check(shows("Position found"), "gps: done, back to the position");

  ether.hears = [](int, int) { return false; };
  tap(270, kAbove);
  tap(200, 176 + 54);
  tap(270, kFootAbove);
  run(90000);
  check(shows("Not delivered") && shows("Try again"), "gps: failure shown");
  shot("36-not-delivered");
  ether.hears = [](int, int) { return true; };
  tap(270, kFootAbove);
  run(20000);
  check(shows("Delivered"), "gps: sent again");
  tap(270, kFoot);

  tap(270, kAbove);
  all = conversations();
  row = 0;
  while (row < static_cast<int>(all.size()) && !all[row].channel) row++;
  shot("37a-recipients-many");
  for (; row >= 7; row -= 7) {
    before = refreshes;
    tap(486, kFoot);
    check(refreshes == before + 1, "gps: next recipients with the arrow, one refresh");
  }
  tap(200, 176 + 54 + 108 * row);
  check(shows("This channel is public"), "gps: a channel is public, said before sending");
  shot("37-message-channel");
  tap(270, kFootAbove);
  run(8000);
  check(shows("no confirmation"), "gps: sent to the channel");
  shot("38-sent-channel");
  tap(270, kFoot);
  home();
}

void testLimits() {
  gps::Status &s = gpsSim.status;
  gps::start();
  gpsSim.status.satellitesUsed = 12;
  gpsSim.locate(-45.888888, -170.488888, -1288.4f, 104.8f, 225);
  s.track.distanceM = 102400;
  s.track.durationS = 12 * 3600 + 34 * 60;
  s.track.ascentM = 12888;
  drawHike(102400);
  s.track.points = 45240;
  openGps();
  check(shows("102.4") && shows("12:34") && shows("12888"), "gps: long track");
  shot("39-long");
  tabPosition();
  check(shows("-45.88889°") && shows("-170.48889°") && shows("-1288"), "gps: negative coordinates");
  shot("40-negative");
  gpsSim.locate(43.5, 4.1, -0.3f, 0, 0);
  tap(270, 400);
  check(!shows("-0"), "gps: sea level without a minus sign");
  gps::setInterval(10);
  s.missedPoints = 188;
  s.track.points = 2888;
  s.track.distanceM = 888800;
  s.track.durationS = 188 * 3600;
  gpsSim.rest(599);
  tabTrack();
  shot("41-longest");
  home();
  shot("41b-longest-home");
  openGps();
  tap(kRight, kLast);
  shot("42-longest-stop");
  tap(270, kFootHigh);
  home();
  gpsSim.status = {};
  // A normal day, for the eye.
  gps::start();
  s.satellitesUsed = 11;
  gpsSim.locate(45.924, 6.869, 1218, 4.3f, 200);
  s.track.distanceM = 14280;
  s.track.durationS = 4 * 3600 + 12 * 60;
  s.track.ascentM = 612;
  drawHike(14280);
  s.track.points = 15100;
  openGps();
  shot("43-day");
  gps::stop();
  pass(1);
  shot("44-day-saved");
  home();
}

void testLeaks() {
  gpsSim.locate(45.924, 6.869, 1218, 4.3f, 200);
  const auto cycle = [] {
    openGps();
    tabTrack();
    tap(270, kAbove);
    back();
    tabTime();
    tabPosition();
    tap(270, kAbove);
    tap(200, 230);
    home();
  };
  cycle();
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 100; i++) cycle();
  check(shows("Reader") && liveBlocks == blocks, "gps: no block lost after 100 openings/closings");
}

}  // namespace

void gpsShot(const char *name, const char *app) { shot(name, app); }

void testGps() {
  setenv("TZ", rtc::kTimezone, 1);
  tzset();
  powerSim.clock = {};
  powerSim.clock.tm_year = 126;
  powerSim.clock.tm_mon = 11;
  powerSim.clock.tm_mday = 25;
  powerSim.clock.tm_hour = 14;
  powerSim.clock.tm_min = 5;
  powerSim.clockValid = true;
  testPosition();
  testTrack();
  testLongHike();
  testTime();
  testSend();
  testLimits();
  testLeaks();
  gps::turnOff();
  powerSim.clockValid = false;
}
