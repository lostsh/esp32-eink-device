// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SPI.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// Bus shared by the SD card and the SX1262. SPIClass already serializes each transaction;
// this lock protects sequences (a complete radio command, a file access).
// Rule: hold it for one block, never for a whole file, otherwise the radio
// misses packets.
namespace spi_bus {

void begin();

// Radio and GPS have their own regulator, switched together. It is on if the radio is wanted, if the GPS
// is on, and during SD access: otherwise the bus lines would power the radio.
void disableRadio();     // once, at boot
void powerGps(bool on);  // without effect on the supply when the radio is wanted
void idle();             // cuts if the bus is no longer in use; from loop() only
void cutRail();          // cuts right away, lock held

class Lock {
 public:
  Lock();
  ~Lock();
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;
};

// Without waiting: true if the bus was free. It stays so until destruction.
class TryLock {
 public:
  TryLock();
  ~TryLock();
  TryLock(const TryLock &) = delete;
  TryLock &operator=(const TryLock &) = delete;
  explicit operator bool() const { return held_; }

 private:
  const bool held_;
};

}  // namespace spi_bus
