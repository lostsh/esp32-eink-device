// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "rtc.h"

#include <Arduino.h>
#include <Wire.h>
#include <sys/time.h>

#include <atomic>

#include "pins.h"

namespace rtc {

static constexpr uint8_t kSecondsReg = 0x02;
static std::atomic<bool> reliable{false};

static uint8_t toBcd(int v) { return v / 10 << 4 | v % 10; }
static bool fromBcd(uint8_t raw, int min, int max, int *out) {
  *out = (raw >> 4) * 10 + (raw & 0x0F);
  return (raw & 0x0F) <= 9 && *out >= min && *out <= max;
}

// newlib has no timegm().
static time_t toEpoch(int year, int month, int day, int h, int m, int s) {
  static constexpr int kBefore[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  // Valid from 2001 to 2099: every year that is a multiple of 4 is a leap year.
  const int leapDays = (year - 1969) / 4 + (year % 4 == 0 && month > 2);
  const time_t days = (year - 1970) * 365 + leapDays + kBefore[month - 1] + day - 1;
  return ((days * 24 + h) * 60 + m) * 60 + s;
}

static bool readChip(time_t *out) {
  Wire.beginTransmission(I2C_ADDR_RTC);
  Wire.write(kSecondsReg);
  if (Wire.endTransmission() != 0 || Wire.requestFrom(I2C_ADDR_RTC, 7) != 7) return false;
  uint8_t r[7];
  for (uint8_t &b : r) b = Wire.read();
  // VL bit: the backup voltage dropped too low, the time is no longer reliable.
  if (r[0] & 0x80) return false;
  int s, m, h, day, month, year;
  if (!fromBcd(r[0] & 0x7F, 0, 59, &s) || !fromBcd(r[1] & 0x7F, 0, 59, &m) || !fromBcd(r[2] & 0x3F, 0, 23, &h) ||
      !fromBcd(r[3] & 0x3F, 1, 31, &day) || !fromBcd(r[5] & 0x1F, 1, 12, &month) || !fromBcd(r[6], 0, 99, &year))
    return false;
  if (year < 25) return false;  // older than this firmware
  *out = toEpoch(2000 + year, month, day, h, m, s);
  return true;
}

static bool setSystem(time_t t) {
  const timeval tv = {t, 0};
  return settimeofday(&tv, nullptr) == 0;
}

void begin() {
  setenv("TZ", kTimezone, 1);
  tzset();
  time_t t;
  if (readChip(&t) && setSystem(t)) reliable = true;
  tm local;
  char text[24] = "unknown";
  if (now(&local)) strftime(text, sizeof text, "%d/%m/%Y %H:%M:%S", &local);
  log_i("RTC time: %s", text);
}

bool now(tm *local) {
  if (!reliable) return false;
  const time_t t = time(nullptr);
  return localtime_r(&t, local) != nullptr;
}

void save() {
  const time_t t = time(nullptr);
  tm u;
  gmtime_r(&t, &u);
  if (u.tm_year < 125 || u.tm_year > 199) return;
  reliable = true;
  Wire.beginTransmission(I2C_ADDR_RTC);
  Wire.write(kSecondsReg);
  Wire.write(toBcd(u.tm_sec));  // also clears the VL bit
  Wire.write(toBcd(u.tm_min));
  Wire.write(toBcd(u.tm_hour));
  Wire.write(toBcd(u.tm_mday));
  Wire.write(u.tm_wday);
  Wire.write(toBcd(u.tm_mon + 1));
  Wire.write(toBcd(u.tm_year - 100));
  if (Wire.endTransmission() != 0)
    log_e("cannot write the RTC");
  else
    log_i("RTC set");
}

bool set(tm local) {
  local.tm_isdst = -1;  // deduced from the date
  const time_t t = mktime(&local);
  if (t == static_cast<time_t>(-1) || !setSystem(t)) return false;
  save();
  return true;
}

bool setUtc(time_t utc) {
  tm u;
  if (!gmtime_r(&utc, &u) || u.tm_year < 125 || u.tm_year > 199 || !setSystem(utc)) return false;
  save();
  return true;
}

void resync() {
  time_t t;
  if (!reliable || !readChip(&t)) return;
  const long drift = static_cast<long>(time(nullptr) - t);
  if (labs(drift) >= 2 && setSystem(t)) log_i("system time adjusted by %ld s", -drift);
}

}  // namespace rtc
