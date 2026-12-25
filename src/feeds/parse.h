// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "byte_source.h"
#include "model.h"

// Streaming parsers: no response is ever loaded whole. Each function
// returns false, without touching its output, if the response is unreadable or empty.
namespace feeds {

bool parsePlace(ByteSource &in, Weather &out);    // Open-Meteo geocoding: name and coordinates
bool parseWeather(ByteSource &in, Weather &out);  // keeps the city and the coordinates
bool parseCertFr(ByteSource &in, Section &out);
bool parseExploited(ByteSource &in, Section &out);
bool parseLobsters(ByteSource &in, Section &out);
bool parseLinuxFr(ByteSource &in, Section &out);

// Local cache.
std::string serialize(const Dashboard &d);
bool deserialize(ByteSource &in, Dashboard &out);

// "Rain likely 15:00 to 18:00", or "No rain expected".
std::string rainSummary(const Weather &w);

}  // namespace feeds
