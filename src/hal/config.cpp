// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <ArduinoJson.h>

#include "hal.h"
#include "storage.h"

namespace hal {

const char *readConfig(Config &out) {
  if (!status().sd) return "No SD card";
  std::string text;
  if (!storage::read("/config.json", text)) return "No config.json on the SD card";
  JsonDocument doc;
  if (deserializeJson(doc, text) != DeserializationError::Ok) return "config.json is malformed";
  out.ssid = doc["wifi_ssid"] | "";
  out.password = doc["wifi_password"] | "";
  out.city = doc["city"] | "Paris";
  out.contact = doc["contact"] | "";
  const int vcom = doc["vcom_mv"] | EPD_VCOM_MV;
  if (vcom >= 500 && vcom <= 3000) out.vcomMv = vcom;
  return out.ssid.empty() ? "wifi_ssid is missing from config.json" : nullptr;
}

}  // namespace hal
