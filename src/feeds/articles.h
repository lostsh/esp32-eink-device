// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Texts of the articles, readable without a network: one small HTML file per item, in one folder of the SD card.
#include <functional>

#include "model.h"

namespace feeds {

static constexpr size_t kMaxArticle = 64 * 1024;

// Cuts the end of an HTML text that is too long, and says so.
void shorten(std::string &html);
// Never 0.
uint32_t textVersion(const std::string &text);

// Keeps the text of `item`, which gets its version. Nothing is written if the card already has it. If the card
// refuses it, the item keeps the text it had in `before`, the same section at the previous sync.
void keepText(Item &item, const Section &before, const std::string &html);
// Same for alerts just read, whose texts are downloaded one by one: only the new and the changed ones, and
// not after two failures.
void keepAlerts(Section &alerts, const Section &before,
                const std::function<bool(const Item &alert, std::string &html)> &download);
bool readText(const Item &item, std::string &html);
// Removes the texts of the items that left the dashboard.
void removeOldTexts(const Dashboard &d);

}  // namespace feeds
