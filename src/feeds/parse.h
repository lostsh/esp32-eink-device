// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>

#include "byte_source.h"
#include "model.h"

// Streaming parsers: no response is ever loaded whole. Each function
// returns false, without touching its output, if the response is unreadable or empty.
namespace feeds {

// Receives an item and its text, as simple HTML, when the feed contains it. May change Item::text.
using OnText = std::function<void(Item &, const std::string &html)>;

bool parsePlace(ByteSource &in, Weather &out);    // Open-Meteo geocoding: name and coordinates
bool parseWeather(ByteSource &in, Weather &out);  // keeps the city and the coordinates
bool parseCertFr(ByteSource &in, Section &out);   // Item::text: version of the text that parseAlert() would give
bool parseExploited(ByteSource &in, Section &out, const OnText &onText = nullptr);
bool parseLobsters(ByteSource &in, Section &out);
bool parseLinuxFr(ByteSource &in, Section &out, const OnText &onText = nullptr);

// The feed of CERT-FR only has the first lines of an alert: its text is in another document.
std::string alertUrl(const Item &alert);  // empty if the item is not an alert of CERT-FR
bool parseAlert(ByteSource &in, const Item &alert, std::string &html);

// Local cache.
std::string serialize(const Dashboard &d);
bool deserialize(ByteSource &in, Dashboard &out);

// "Rain likely 15:00 to 18:00", or "No rain expected".
std::string rainSummary(const Weather &w);

}  // namespace feeds
