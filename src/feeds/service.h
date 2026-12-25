// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "model.h"

// Background sync: Wi-Fi on, sources read, cache written, Wi-Fi off.
namespace feeds {

enum class SyncState : uint8_t { Idle, Running, Failed };

struct Snapshot {
  Dashboard data;
  SyncState state = SyncState::Idle;
  std::string message;  // cause of the failure, otherwise empty
};

void begin();  // reloads the cache
void sync();   // no effect if a sync is already running
bool syncDue();
uint32_t revision();  // changes whenever snapshot() changes
Snapshot snapshot();

}  // namespace feeds
