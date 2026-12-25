// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include <Preferences.h>

#include "gps/engine.h"
#include "hal.h"
#include "pins.h"
#include "spi_bus.h"

namespace gps {

static constexpr uint32_t kDefaultBaud = 9600;  // L76K after power-on
static constexpr uint32_t kFastBaud = 38400;    // MIA-M10Q; the L76K is switched to it for shorter bursts
static constexpr uint32_t kSilentMs = 4000;     // without a valid sentence: try the other speed
static constexpr uint32_t kMissingMs = 12000;
static constexpr uint32_t kTickMs = 200;
static constexpr uint32_t kOffTickMs =
    10000;  // a track may be waiting for the SD card; and the engine's clock freezes after 25 days without a call

// The module sends one burst of sentences per second; the CPU can sleep in between.
static constexpr uint32_t kPeriodMs = 1000;
static constexpr uint32_t kJitterMs = 40;
static constexpr uint32_t kQuietMs = 100;  // end of a burst
static constexpr uint32_t kEarlyMs = 60;   // wake-up before the next one
static constexpr uint32_t kPollMs = 30;    // checked less often than this, the start of a burst is unknown
static constexpr int kSteadyBursts = 3;

// Long hike. A cold start takes 30 s with a clear sky, and starts over at each interruption.
static constexpr uint32_t kMinuteMs = 60000;
static constexpr uint32_t kFirstPointMs = 5 * kMinuteMs;
static constexpr uint32_t kAttemptMs = 150000;
static constexpr uint32_t kNothingHeardMs = 45000;
static constexpr uint32_t kMinRestMs = 20000;

// A reset during a recording (crash, brownout, reset button) starts a new one by itself.
static constexpr uint32_t kRestartDelayMs = 5000;            // after the first screen
static constexpr uint32_t kRestartStableMs = 2 * kMinuteMs;  // without another reset: the count starts over
static constexpr uint8_t kMaxRestarts = 3;                   // in a row

static Engine *engine;
static Preferences prefs;
static bool wanted = false;   // turned on by the user
static bool opened = false;   // powered, serial port open
static bool resting = false;  // wanted, off until nextAt
static Recording recording = Recording::Idle;
static int interval = 0;
static Power shownPower = Power::Off;
static uint32_t extraRevision = 0;

static uint32_t openedAt = 0, tickAt = 0;
static uint32_t baud = kDefaultBaud;
static bool isL76k = false;   // remembered: at 38400 baud nothing tells the two modules apart
static bool found = false;    // valid sentences are arriving
static bool located = false;  // a position since power-on
static bool fastAsked = false, fastRefused = false;
static bool keepsSettings = false;  // even with the power cut: its backup pin is supplied
static int setupStep = 0;
static uint32_t epochs = 0, aliveAt = 0;

static uint32_t burstAt = 0, lastByteAt = 0, polledAt = 0;
static int steady = 0;  // consecutive bursts one second apart
static uint32_t irregular = 0;

static uint32_t attemptAt = 0, nextAt = 0, shownMinutes = 0;
static uint32_t missesInARow = 0;

static uint8_t mark = 0;  // copy of the "recording" setting: 0 not recording, otherwise 1 + restarts in a row
static uint32_t begunAt = 0;
static bool restartDue = false, restarted = false;

static void setMark(uint8_t value) {
  if (value != mark) prefs.putUChar("recording", mark = value);
}

static bool hiking() { return interval && recording == Recording::Active; }

// --- Module -----------------------------------------------------------------

static void send(const char *body) {
  uint8_t sum = 0;
  for (const char *c = body; *c; c++) sum ^= *c;
  char line[64];
  const int n = snprintf(line, sizeof line, "$%s*%02X\r\n", body, sum);
  Serial1.write(reinterpret_cast<const uint8_t *>(line), n);
}

static void setBaud(uint32_t value) {
  Serial1.flush();  // the end of a command must leave at the old speed; about 15 ms
  Serial1.updateBaudRate(value);
  baud = value;
  aliveAt = millis();
  steady = 0;
}

// L76K, Quectel protocol specification 1.1. One command per second: it may miss the second of two in a
// row. A module that ignores them keeps working, only with longer bursts.
static void configure() {
  switch (setupStep) {
    case 0:
      send("PCAS04,7");  // GPS + BeiDou + GLONASS, instead of the first two
      break;
    case 1:
      if (baud == kFastBaud || fastRefused) break;
      send("PCAS01,3");
      setBaud(kFastBaud);
      fastAsked = true;
      break;
    case 2:
      send("PCAS03,1,0,1,1,1,0,0,0,0,0,,,0,0");  // only GGA, GSA, GSV and RMC
      break;
    default:
      return;
  }
  setupStep++;
}

static void open(uint32_t now) {
  spi_bus::powerGps(true);                      // first: a serial port at rest is high, it would power the module
  if (!Serial1) Serial1.setRxBufferSize(4096);  // several seconds: a screen refresh blocks loop()
  Serial1.begin(baud, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
  Serial1.write(0xFF);  // wakes a MIA-M10Q from standby
  engine->powered(true, now);
  epochs = engine->epochs();
  openedAt = aliveAt = attemptAt = lastByteAt = now;
  opened = true;
  resting = found = located = fastAsked = false;
  setupStep = steady = 0;
  irregular = 0;
}

static void sleepUblox() {
  // UBX-RXM-PMREQ: software standby with no time limit, woken by activity on RXD.
  uint8_t m[] = {0xB5, 0x62, 0x02, 0x41, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x06, 0, 0, 0, 0x08, 0, 0, 0, 0, 0};
  for (size_t i = 2; i < sizeof m - 2; i++) {
    m[sizeof m - 2] += m[i];
    m[sizeof m - 1] += m[sizeof m - 2];
  }
  Serial1.write(m, sizeof m);
}

static void close(uint32_t now) {
  if (!opened) return;
  opened = false;
  log_i("GPS: closed after %u s, %u bursts, %u irregular", (now - openedAt) / 1000, engine->epochs(), irregular);
  engine->powered(false, now);
  // The L76K has neither a sleep command nor a wired pin (PCAS12 is ignored, verified): only cutting
  // the power turns it off.
  if (powerShared() && found && !isL76k) sleepUblox();
  Serial1.flush();
  Serial1.end();
  if (powerShared()) {
    for (int pin : {PIN_GPS_TX, PIN_GPS_RX}) pinMode(pin, INPUT_PULLUP);
  } else {
    spi_bus::powerGps(false);
    if (isL76k && !keepsSettings) baud = kDefaultBaud;
  }
}

static void readPort(uint32_t now) {
  static uint8_t buffer[512];
  if (Serial1.available()) {
    if (now - lastByteAt > kQuietMs) {
      const uint32_t error = now - burstAt - kPeriodMs + kJitterMs;
      if (now - polledAt <= kPollMs && error <= 2 * kJitterMs) {
        steady++;
      } else {
        if (steady >= kSteadyBursts) irregular++;
        steady = 0;
      }
      burstAt = now;
    }
    lastByteAt = now;
    while (Serial1.available()) {
      const size_t n = Serial1.read(buffer, sizeof buffer);
      if (!n) break;
      engine->feed(reinterpret_cast<const char *>(buffer), n, now);
    }
  }
  polledAt = now;
}

static void watchModule(uint32_t now) {
  if (engine->epochs() != epochs) {
    epochs = engine->epochs();
    aliveAt = now;
    fastAsked = false;
    if (!found) {
      found = true;
      if (baud == kDefaultBaud) keepsSettings = false;  // its backup supply is empty
      if (baud == kDefaultBaud && !isL76k) prefs.putBool("l76k", isL76k = true);
      log_i("GPS %s: sentences at %u baud, %u ms after power-on", isL76k ? "L76K" : "MIA-M10Q", baud, now - openedAt);
      if (isL76k && baud == kFastBaud) {
        setupStep = 2;
        if (!powerShared() && !keepsSettings) log_i("GPS L76K: keeps its settings with the power cut");
        keepsSettings = !powerShared();
      }
    }
    if (isL76k) configure();
    return;
  }
  if (now - aliveAt < kSilentMs) return;
  if (fastAsked) {
    fastRefused = true;
    log_i("GPS L76K: stays at %u baud", kDefaultBaud);
  }
  found = fastAsked = false;
  setBaud(baud == kDefaultBaud ? kFastBaud : kDefaultBaud);
  Serial1.write(0xFF);
}

// --- Long hike --------------------------------------------------------------

static void rest(uint32_t now, bool saved) {
  if (saved) {
    missesInARow = 0;
  } else {
    engine->missed();
    missesInARow++;
  }
  log_i("GPS: %s after %u s", saved ? "point saved" : "no point", (now - attemptAt) / 1000);
  engine->flush();  // while the power is on: the SD card needs it too
  const uint32_t period = interval * kMinuteMs;
  nextAt = attemptAt + period;  // from one start to the next
  if (!saved || static_cast<int32_t>(nextAt - now) < static_cast<int32_t>(kMinRestMs)) nextAt = now + period;
  if (missesInARow >= 2 && interval < 30) nextAt += period;  // a building, a train: try less often
  close(now);
  resting = true;
}

static bool hopeless(uint32_t now) {
  const uint32_t spent = now - attemptAt;
  const Status s = engine->status();
  if (!s.track.points) return spent > kFirstPointMs;
  return spent > min(kAttemptMs, interval * 45000U) || (spent > kNothingHeardMs && !s.bestSignalDb);
}

static uint32_t restLeftMs(uint32_t now) {
  const int32_t left = static_cast<int32_t>(nextAt - now);
  return left > 0 ? left : 0;
}

// --- Interface --------------------------------------------------------------

bool powerShared() { return hal::radioWanted(); }

void begin() {
  engine = new Engine;
  prefs.begin("gps");
  isL76k = prefs.getBool("l76k", false);
  const int saved = prefs.getUChar("interval", 0);
  for (int minutes : kIntervals)
    if (minutes == saved) interval = saved;
  engine->setInterval(interval);
  begunAt = millis();
  mark = prefs.getUChar("recording", 0);
  if (mark > kMaxRestarts) {
    log_e("GPS: %u resets in a row while recording, recording given up", mark);
    setMark(0);
  } else if (mark) {
    setMark(mark + 1);  // now: the next reset may come before the recording starts
    restartDue = true;
  }
  // The module starts with the radio. A MIA-M10Q can be put to sleep: find it, then update() closes it.
  if (powerShared() && !isL76k) open(millis());
}

void turnOn() {
  wanted = true;
  if (!opened) open(millis());  // when resting: does not wait for the next point
}

void turnOff() {
  stop();
  wanted = resting = false;
  close(millis());
}

void setInterval(int minutes) {
  if (minutes == interval) return;
  interval = minutes;
  prefs.putUChar("interval", minutes);
  engine->setInterval(minutes);
  missesInARow = 0;
  attemptAt = millis();
  if (resting && (hiking() || !interval)) open(attemptAt);
}

Result start() {
  hal::mountSd();  // a card inserted after the boot
  const uint32_t now = millis();
  const Result result = engine->start(now);
  if (result != Result::Ok) return result;
  recording = Recording::Active;
  if (!mark) setMark(1);
  missesInARow = 0;
  attemptAt = now;
  turnOn();
  return result;
}

void pause() {
  if (recording != Recording::Active) return;
  setMark(0);
  const uint32_t now = millis();
  engine->pause(now);
  recording = Recording::Paused;
  if (!interval) return;
  engine->flush();
  close(now);
  resting = true;
}

void resume() {
  if (recording != Recording::Paused) return;
  const uint32_t now = millis();
  engine->resume(now);
  recording = Recording::Active;
  setMark(1);
  attemptAt = now;
  if (resting) open(now);
}

void stop() {
  if (recording == Recording::Idle) return;
  setMark(0);
  engine->stop(millis());
  recording = Recording::Idle;
  // The hike is over: do not turn the module back on just because it is no longer resting.
  if (resting) wanted = resting = false;
}

static void restartRecording(uint32_t now) {
  if (restartDue && now - begunAt >= kRestartDelayMs) {
    restartDue = false;
    if (recording != Recording::Idle) return;  // the user was faster
    restarted = start() == Result::Ok;
    if (restarted) {
      log_i("GPS: reset during a recording, a new one is started (%u of %u in a row)", mark - 1, kMaxRestarts);
    } else {
      log_e("GPS: reset during a recording, no new one: no SD card");
      setMark(0);
    }
  }
  if (restarted && now - begunAt >= kRestartStableMs) {
    restarted = false;
    if (mark) setMark(1);
  }
}

static Power currentPower(uint32_t now) {
  if (!wanted) return Power::Off;
  if (resting) return Power::Resting;
  if (found) return Power::On;
  return now - openedAt < kMissingMs ? Power::Starting : Power::Missing;
}

void update() {
  if (!engine) return;
  restartRecording(millis());
  const uint32_t now = millis();
  if (opened) {
    readPort(now);
    watchModule(now);
  }
  if (now - tickAt >= (wanted || opened ? kTickMs : kOffTickMs)) {
    tickAt = now;
    engine->tick(now);
    if (opened && !located && engine->status().fix.valid) {
      located = true;  // about 30 s: cold start; a few seconds: the module kept its orbit data
      log_i("GPS: position after %u s", (now - openedAt) / 1000);
    }
    if (opened && !wanted && (found || now - openedAt > kMissingMs)) close(now);
    if (opened && hiking()) {
      if (engine->pointSaved())
        rest(now, true);
      else if (hopeless(now))
        rest(now, false);
    }
    // "Locate now" during a pause: back to rest, nothing else would turn it off.
    if (opened && wanted && interval && recording == Recording::Paused && now - openedAt > kAttemptMs) {
      close(now);
      resting = true;
    }
  }
  if (resting && hiking() && !restLeftMs(now)) open(now);

  const Power power = currentPower(now);
  const uint32_t minutes = resting && hiking() ? restLeftMs(now) / kMinuteMs : 0;
  if (power != shownPower || minutes != shownMinutes) extraRevision++;
  shownPower = power;
  shownMinutes = minutes;
}

// Before a deliberate power-off or restart, which ends the recording.
void flush() {
  if (!engine) return;
  restartDue = false;
  setMark(0);
  engine->flush();
}

uint32_t idleMs() {
  const uint32_t now = millis();
  if (resting) return hiking() ? restLeftMs(now) : UINT32_MAX;
  if (!opened) return UINT32_MAX;
  // The serial port hears nothing during sleep: only sleep once the rhythm is known. A burst that
  // comes early or not at all resets `steady`; its damaged sentences fail their checksum.
  if (steady < kSteadyBursts || now - lastByteAt < kQuietMs) return 0;
  const int32_t left = static_cast<int32_t>(burstAt + kPeriodMs - kEarlyMs - now);
  return left > 0 ? left : 0;
}

uint32_t revision() { return engine ? engine->revision() + extraRevision : 0; }

Status status() {
  if (!engine) return {};
  Status s = engine->status();
  const uint32_t now = millis();
  s.power = currentPower(now);
  s.intervalMin = interval;
  s.nextPointS = resting && hiking() ? (restLeftMs(now) + 999) / 1000 : 0;
  return s;
}

std::vector<Point> shape(size_t max) { return engine ? engine->shape(max) : std::vector<Point>(); }

bool satelliteTime(time_t *utc) { return engine && engine->satelliteTime(millis(), utc); }

}  // namespace gps
