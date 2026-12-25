// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// French hyphenation with Liang's method, using the TeX patterns.
#include <stddef.h>
#include <stdint.h>

namespace reader {

static constexpr size_t kMaxHyphenWord = 40;

// `word`: letters and apostrophes only. cuts[i] becomes true if a break is allowed before word[i].
// Leaves at least two letters before the break and three after.
void hyphenateFrench(const uint32_t *word, size_t size, bool *cuts);

// Letter known to the hyphenation (or apostrophe).
bool isWordLetter(uint32_t cp);

}  // namespace reader
