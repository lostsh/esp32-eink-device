// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>

#include "core/app_manager.h"
#include "feeds/service.h"
#include "gps/service.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "hike/service.h"
#include "mesh/service.h"

// LVGL and e-ink rendering run in loop(); the default 8 KB is tight.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

void setup() {
  power::resumeOff();
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  // Drop the log rather than wait when the PC is not reading. Only write with log_i()/log_e():
  // with this setting, a Serial.print() longer than the buffer can block.
  Serial.setTxTimeoutMs(0);
  Serial.setDebugOutput(true);
  hal::begin();
  if (!hal::status().display) {
    log_e("display not found, stopping");
    for (;;) delay(1000);
  }
  feeds::begin();
  messaging::begin();
  gps::begin();
  hike::begin();
  app_manager::begin();
}

void loop() {
  gps::update();  // first: right after a wake-up, before a screen refresh
  app_manager::update();
  hike::update(millis());
  messaging::update();
  power::idle(app_manager::busy() || hike::busy());
}
