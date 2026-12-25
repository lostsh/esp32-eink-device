// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hyphen.h"

#include <string.h>

#include <algorithm>
#include <iterator>

namespace reader {

struct Pattern {
  const char *letters;
  const char *levels;
};

static constexpr Pattern kPatterns[] = {
#include "hyphen_fr.inc"
};
static constexpr size_t kLongest = 16;

// Lowercase in Windows-1252, the table's encoding; 0 if it is not a French letter.
static uint8_t fold(uint32_t cp) {
  if (cp == '\'' || cp == 0x2019) return '\'';
  if (cp == 0x152 || cp == 0x153) return 0x9C;
  if (cp >= 'A' && cp <= 'Z') return cp + 32;
  if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 32;
  if ((cp >= 'a' && cp <= 'z') || (cp >= 0xDF && cp <= 0xFF && cp != 0xF7)) return cp;
  return 0;
}

bool isWordLetter(uint32_t cp) { return fold(cp) != 0; }

void hyphenateFrench(const uint32_t *word, size_t size, bool *cuts) {
  std::fill_n(cuts, size, false);
  if (size < 5 || size > kMaxHyphenWord) return;
  char text[kMaxHyphenWord + 2];
  char levels[kMaxHyphenWord + 3] = {};
  const size_t total = size + 2;
  text[0] = text[total - 1] = '.';
  for (size_t i = 0; i < size; i++) text[i + 1] = static_cast<char>(fold(word[i]));

  for (size_t from = 0; from < total; from++) {
    // The patterns are sorted: each extra letter narrows the range of candidates.
    const Pattern *low = std::begin(kPatterns), *high = std::end(kPatterns);
    for (size_t n = 0; n < kLongest && from + n < total && low < high; n++) {
      const uint8_t c = text[from + n];
      low = std::partition_point(low, high, [=](const Pattern &p) { return static_cast<uint8_t>(p.letters[n]) < c; });
      high = std::partition_point(low, high, [=](const Pattern &p) { return static_cast<uint8_t>(p.letters[n]) == c; });
      if (low == high || low->letters[n + 1]) continue;
      for (size_t i = 0; i <= n + 1; i++) levels[from + i] = std::max(levels[from + i], low->levels[i]);
    }
  }
  size_t start = 0;  // after the last apostrophe: "l'aven-ture", never "l'a-venture"
  for (size_t i = 0; i < size; i++)
    if (text[i + 1] == '\'') start = i + 1;
  for (size_t i = start + 2; i + 3 <= size; i++) cuts[i] = (levels[i + 1] - '0') & 1 && levels[i + 1];
}

}  // namespace reader
