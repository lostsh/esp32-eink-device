// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// MeshCore "EU/UK (Narrow)" channel, from https://api.meshcore.nz/api/v1/config.
// 869.4-869.65 MHz band, French regulator decision Arcep 2014-1263 as amended (2021-1589): 500 mW ERP (27 dBm) and 10%
// of the time, measured over any one-hour period.
#include <stdint.h>

namespace messaging {

constexpr float kFreqMhz = 869.618f;
constexpr float kBandwidthKhz = 62.5f;
constexpr int kSpreading = 8;
constexpr int kCodingRate = 8;
constexpr int kPreamble = 32;  // same as MeshCore for SF8

constexpr int kPowers[] = {10, 14, 17, 20, 22};  // dBm; 22: SX1262 maximum
constexpr int kDefaultPower = 14;

constexpr uint32_t kHourMs = 3600 * 1000;
constexpr uint32_t kAirtimeLimitMs = kHourMs / 10;

// Airtime of a LoRa packet (explicit header, CRC), rounded up.
constexpr uint32_t airtimeMs(int bytes) {
  constexpr int kSymbolUs = 4096;  // 2^SF / bandwidth
  const int bits = 8 * bytes - 4 * kSpreading + 28 + 16;
  const int blocks = bits > 0 ? (bits + 4 * kSpreading - 1) / (4 * kSpreading) : 0;
  const int quarterSymbols = 4 * (kPreamble + 8 + blocks * kCodingRate) + 17;
  return (static_cast<uint32_t>(quarterSymbols) * kSymbolUs / 4 + 999) / 1000;
}

}  // namespace messaging
