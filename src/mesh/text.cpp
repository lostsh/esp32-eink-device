// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <stdint.h>
#include <string.h>

namespace messaging {

// Length of the valid UTF-8 sequence at the start of `s`, 0 if it is invalid.
static int decode(const uint8_t *s, uint32_t *cp) {
  if (s[0] < 0x80) {
    *cp = s[0];
    return 1;
  }
  const int length = s[0] >= 0xF0 ? 4 : s[0] >= 0xE0 ? 3 : 2;
  static constexpr uint32_t kSmallest[] = {0, 0, 0x80, 0x800, 0x10000};
  if (s[0] < 0xC0 || s[0] > 0xF4) return 0;
  *cp = s[0] & (0x7F >> length);
  for (int i = 1; i < length; i++) {
    if ((s[i] & 0xC0) != 0x80) return 0;  // also covers the final zero
    *cp = *cp << 6 | (s[i] & 0x3F);
  }
  if (*cp < kSmallest[length] || *cp > 0x10FFFF || (*cp >= 0xD800 && *cp < 0xE000)) return 0;
  return length;
}

static bool invisible(uint32_t cp) {
  return cp == 0xAD || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0x202A && cp <= 0x202E) ||
         (cp >= 0x2060 && cp <= 0x206F) || (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0xFEFF;
}

size_t clean(char *out, size_t size, const char *in) {
  const auto *s = reinterpret_cast<const uint8_t *>(in);
  size_t n = 0;
  while (*s) {
    uint32_t cp = 0;
    const char *bytes = reinterpret_cast<const char *>(s);
    int length = decode(s, &cp);
    s += length ? length : 1;
    if (!length) {
      if (n && out[n - 1] == '?') continue;
      bytes = "?";
      length = 1;
    } else if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) {
      bytes = " ";
      length = 1;
    } else if (cp == 0x202F || cp == 0x2009) {
      bytes = "\xC2\xA0";  // thin spaces, missing from the fonts
      length = 2;
    } else if (invisible(cp)) {
      continue;
    }
    if (n + length >= size) break;
    memcpy(out + n, bytes, length);
    n += length;
  }
  while (n && out[n - 1] == ' ') n--;
  out[n] = 0;
  return n;
}

}  // namespace messaging
