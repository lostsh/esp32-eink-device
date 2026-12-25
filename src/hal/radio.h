// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Dispatcher.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "hal.h"

// SX1262 on the European MeshCore channel. begin() starts listening; after that only the mesh
// task uses it, through messaging::Gate, which decides whether a transmission is allowed.
namespace radio {

bool begin();
hal::RadioStats stats();

mesh::Radio &driver();
void attach(TaskHandle_t task);  // task woken by every radio interrupt
bool interruptPending();         // a packet is waiting to be read, or a transmission is over
bool deaf();                     // listening could not resume, the mesh task must try again
bool setPower(int dbm);
// Raw radio noise, to create a key. Slow: 10 ms per byte.
void noise(uint8_t *out, size_t size);

// During the bus test, the mesh task keeps calling stressOnce() instead of working.
void setStress(bool on);
bool stressing();
void stressOnce();
void stressCounters(uint32_t *ops, uint32_t *errors);

}  // namespace radio
