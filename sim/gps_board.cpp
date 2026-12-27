// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "gps_board.h"

#include <Arduino.h>
#include <Preferences.h>
#include <lvgl.h>

#include "gps/engine.h"
#include "hal/hal.h"
#include "hal/spi_bus.h"

GpsBoard gpsBoard;

namespace {
bool supplied = false;  // by the GPS; the radio may supply it too
uint32_t onS = 0;       // since power-on
uint32_t moduleBaud = 9600;
std::string line;  // received, not read yet

struct Port {
  uint32_t baud = 0;  // 0: closed
  explicit operator bool() const { return baud; }
  void setRxBufferSize(size_t) {}
  void begin(uint32_t b, int, int, int) { baud = b; }
  void end() {
    baud = 0;
    line.clear();
  }
  void flush() {}
  void updateBaudRate(uint32_t b) { baud = b; }
  size_t available() const { return line.size(); }
  size_t read(uint8_t *out, size_t size) {
    const size_t n = std::min(size, line.size());
    memcpy(out, line.data(), n);
    line.erase(0, n);
    return n;
  }
  void write(uint8_t) {}
  void write(const uint8_t *data, size_t size) {
    if (baud == moduleBaud &&
        std::string(reinterpret_cast<const char *>(data), size).find("PCAS01,3") != std::string::npos)
      moduleBaud = 38400;
  }
} port;

uint32_t boardMillis() { return lv_tick_get(); }
void pinMode(int, int) {}
}  // namespace

namespace spi_bus {
void powerGps(bool on) { supplied = on; }
}  // namespace spi_bus

#define SERIAL_8N1 0
#define INPUT_PULLUP 0
#define log_i(...) (void)0
#define log_e(...) (void)0
#define Serial1 port
#define millis boardMillis
namespace gps_board {
using namespace gps;
using std::min;
}  // namespace gps_board
#define gps gps_board
#include "../src/hal/gps_service.cpp"
#undef gps
#undef millis

bool gps_board::active = false;

void GpsBoard::begin() {
  gps_board::active = true;
  if (!gps_board::engine) gps_board::begin();
}
void GpsBoard::end() {
  gps_board::turnOff();
  gps_board::active = false;
}

void GpsBoard::reboot(int seconds, bool wanted) {
  using namespace gps_board;
  if (wanted) gps_board::flush();
  delete engine;
  engine = nullptr;
  gps_board::wanted = opened = resting = found = located = isL76k = restartDue = restarted = false;
  recording = Recording::Idle;
  interval = 0;
  baud = kDefaultBaud;
  setupStep = 0;
  missesInARow = triedAt = seenAt = cardAt = 0;
  lost = nullptr;
  trackFile.clear();
  port.end();
  supplied = false;
  while (seconds--) second();
  gps_board::begin();
}

void GpsBoard::second() {
  utc++;
  if (!supplied && !hal::radioWanted()) {
    onS = 0;
    moduleBaud = 9600;
    module.up.step(module.rng);
    return;
  }
  onS++;
  poweredS++;
  if (mute || !port) return;
  if (port.baud == moduleBaud)
    line += module.burst(utc, walker, sky && onS >= static_cast<uint32_t>(coldS));
  else
    line += std::string(200, '\xF0');
  if (line.size() > 4096) line.resize(4096);
}
