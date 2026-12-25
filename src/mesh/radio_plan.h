#pragma once
// Canal MeshCore « EU/UK (Narrow) », d'après https://api.meshcore.nz/api/v1/config.
// Bande 869,4-869,65 MHz, décision Arcep 2021-1589 : 500 mW PAR (27 dBm) et 10 % du temps,
// mesurés sur toute période d'une heure.
#include <stdint.h>

namespace messaging {

constexpr float kFreqMhz = 869.618f;
constexpr float kBandwidthKhz = 62.5f;
constexpr int kSpreading = 8;
constexpr int kCodingRate = 8;
constexpr int kPreamble = 32;  // comme MeshCore pour SF8

constexpr int kPowers[] = {10, 14, 17, 20, 22};  // dBm ; 22 : maximum du SX1262
constexpr int kDefaultPower = 14;

constexpr uint32_t kHourMs = 3600 * 1000;
constexpr uint32_t kAirtimeLimitMs = kHourMs / 10;

// Durée d'émission d'un paquet LoRa (en-tête explicite, CRC), arrondie par excès.
constexpr uint32_t airtimeMs(int bytes) {
  constexpr int kSymbolUs = 4096;  // 2^SF / largeur de bande
  const int bits = 8 * bytes - 4 * kSpreading + 28 + 16;
  const int blocks = bits > 0 ? (bits + 4 * kSpreading - 1) / (4 * kSpreading) : 0;
  const int quarterSymbols = 4 * (kPreamble + 8 + blocks * kCodingRate) + 17;
  return (static_cast<uint32_t>(quarterSymbols) * kSymbolUs / 4 + 999) / 1000;
}

}  // namespace messaging
