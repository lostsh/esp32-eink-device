// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

namespace feeds {

// Dates as YYYYMMDD; 0 if unknown.
struct Item {
  std::string title;
  std::string meta;
  std::string url;
  int date = 0;
  uint32_t text = 0;     // version of its text on the SD card (see articles.h), 0 if there is none
  std::string comments;  // address of the discussion, without "https://"
};

struct Section {
  std::vector<Item> items;
  bool stale = false;  // the last sync failed, contents come from an earlier one
};

struct Hour {
  float temperature = 0;
  float rainMm = 0;
  int rainChance = 0;
};

struct Weather {
  std::string query;  // requested city, which the coordinates belong to
  std::string city;   // official name
  float latitude = 0, longitude = 0;
  int date = 0;
  int code = -1;  // WMO weather code, -1 if no data
  float low = 0, high = 0, wind = 0;
  std::string sunrise, sunset;
  Hour hours[24];
  bool stale = false;
};

struct Dashboard {
  Weather weather;
  Section alerts;     // CERT-FR
  Section exploited;  // CIRCL Vulnerability-Lookup
  Section lobsters;
  Section linuxfr;
  std::string syncedAt;
};

}  // namespace feeds
