// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Sleep screen: how it starts, what it shows, how it ends.
#include "gps_sim.h"
#include "hal/hal.h"
#include "power_sim.h"
#include "sim.h"
#include "sim_mem.h"

namespace {
void side() {
  sideFlag = true;
  run(300);
}
void hold() {
  powerSim.homeHeld = true;
  run(300);
}
bool asleep() { return shows("Hold the side button") && powerSim.touchAsleep && powerSim.lightPaused; }
}  // namespace

void testSleep() {
  const PowerSim keptPower = powerSim;
  const gps::Status keptGps = gpsSim.status;
  powerSim.clockValid = true;
  powerSim.clock.tm_year = 126;
  powerSim.clock.tm_mon = 11;
  powerSim.clock.tm_mday = 26;
  powerSim.clock.tm_hour = 14;
  powerSim.clock.tm_min = 5;
  mktime(&powerSim.clock);
  hal::setRadio(false);

  int before = refreshes;
  side();
  check(asleep() && shows("Sleeping since 14:05") && shows("82 %") && shows("GPS: off") && shows("Radio: off") &&
            shows("SD card: OK"),
        "sleep: the side button on the home screen, with the state of the device");
  check(refreshes == before + 1, "sleep: drawn in one refresh");
  save("sleep-1-nothing-on");

  before = refreshes;
  tap(140, 200);
  tap(400, 700);
  side();
  run(50 * 60000);
  check(asleep() && refreshes == before, "sleep: touches and short presses do nothing, no refresh");
  powerSim.clock.tm_hour = 15;
  run(11 * 60000);
  check(refreshes == before + 1 && shows("Updated 15:05") && shows("since 14:05"), "sleep: updated every hour");
  powerSim.clock.tm_mday = 27;
  mktime(&powerSim.clock);
  run(60 * 60000);
  check(shows("since 26 Dec"), "sleep: the date once the day has changed");
  hold();
  check(!powerSim.touchAsleep && !powerSim.lightPaused && shows("Dashboard") && !shows("Turn off the device"),
        "sleep: a long press wakes up, back to the home screen");

  // By itself, from an app, during a hike.
  powerSim.sleepsAlone = true;
  tap(400, 700);
  check(shows("Position"), "sleep: GPS app opened");
  gpsSim.status.intervalMin = 10;
  gpsSim.status.track = {};
  gpsSim.status.track.state = gps::Recording::Active;
  gpsSim.status.track.points = 12;
  gpsSim.status.track.distanceM = 4210;
  gpsSim.rest(500);
  run(4 * 60000);
  check(!shows("Hold the side button"), "sleep: not before five minutes");
  run(70000);
  check(asleep() && shows("GPS: every 10 min") && shows("Track: 12 points, 4.2 km"),
        "sleep: alone after five minutes, with the hike in progress");
  save("sleep-4-recording");
  hal::setRadio(true);
  before = refreshes;
  gpsSim.status.track.error = "SD card removed";
  run(3000);
  check(refreshes == before + 1 && shows("not being saved") && shows("Radio: on"), "sleep: a problem is shown at once");
  save("sleep-2-hike");
  gpsSim.status.track.error = nullptr;
  run(30000);
  check(shows("not being saved"), "sleep: at most one refresh per minute");
  run(31000);
  check(shows("every 10 min") && !shows("not being saved"), "sleep: problem solved");
  hold();
  check(shows("Position") && !powerSim.touchAsleep, "sleep: back to the app left open");
  side();
  check(shows("Dashboard") && !shows("Hold the side"), "sleep: in an app, the side button goes to the home screen");

  gpsSim.status.track.state = gps::Recording::Paused;
  side();
  check(shows("recording paused") && shows("12 points"), "sleep: recording paused");
  hold();
  gpsSim.status = keptGps;
  powerSim.sleepsAlone = false;
  powerSim.clockValid = false;
  side();
  check(asleep() && !shows("since") && !shows("Updated"), "sleep: no time shown when it is unknown");
  save("sleep-3-no-clock");
  hold();

  const long blocks = liveBlocks;
  for (int i = 0; i < 50; i++) side(), hold();
  check(liveBlocks == blocks, "sleep: no block lost after 50 nights");
  powerSim = keptPower;
}
