// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace feeds {

static constexpr char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

static void appendUtf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | cp >> 6);
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | cp >> 12);
    out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x110000) {
    out += static_cast<char>(0xF0 | cp >> 18);
    out += static_cast<char>(0x80 | (cp >> 12 & 0x3F));
    out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

std::string decodeEntities(const std::string &in) {
  static const struct {
    const char *name;
    char value;
  } kNamed[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
  std::string out;
  for (size_t i = 0; i < in.size(); i++) {
    const size_t end = in[i] == '&' ? in.find(';', i) : std::string::npos;
    if (end == std::string::npos || end - i > 10) {
      out += in[i];
      continue;
    }
    const std::string name = in.substr(i + 1, end - i - 1);
    bool known = false;
    if (name.size() > 1 && name[0] == '#') {
      const bool hex = name[1] == 'x' || name[1] == 'X';
      const unsigned long cp = strtoul(name.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
      if (cp > 0) {
        appendUtf8(out, cp);
        known = true;
      }
    }
    for (const auto &e : kNamed) {
      if (name == e.name) {
        out += e.value;
        known = true;
      }
    }
    if (known)
      i = end;
    else
      out += in[i];
  }
  return out;
}

// Decodes a character and advances `i`; 0xFFFD if the sequence is invalid.
static uint32_t nextCodepoint(const std::string &s, size_t &i) {
  const uint8_t lead = s[i++];
  if (lead < 0x80) return lead;
  const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
  if (extra == 0) return 0xFFFD;
  uint32_t cp = lead & (0x3F >> extra);
  for (int k = 0; k < extra; k++) {
    if (i >= s.size() || (static_cast<uint8_t>(s[i]) & 0xC0) != 0x80) return 0xFFFD;
    cp = cp << 6 | (static_cast<uint8_t>(s[i++]) & 0x3F);
  }
  return cp;
}

std::string displayable(const std::string &utf8) {
  std::string out;
  bool space = true;  // also drops leading spaces
  for (size_t i = 0; i < utf8.size();) {
    uint32_t cp = nextCodepoint(utf8, i);
    if (cp == 0x202F || cp == 0x2009) cp = 0xA0;  // thin spaces
    if (cp == 0x2010 || cp == 0x2011 || cp == 0x2212) cp = '-';
    if (cp <= ' ') cp = ' ';
    const bool inFont = (cp >= 0x20 && cp < 0x7F) || (cp >= 0xA0 && cp < 0x180 && cp != 0xAD) || cp == 0x2013 ||
                        cp == 0x2014 || cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D || cp == 0x2022 ||
                        cp == 0x2026 || cp == 0x20AC;
    if (!inFont || (cp == ' ' && space)) continue;
    space = cp == ' ';
    appendUtf8(out, cp);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

int parseDate(const char *text) {
  int y = 0, m = 0, d = 0;
  char month[4] = "";
  while (*text == ' ' || *text == '\n') text++;
  if (sscanf(text, "%4d-%2d-%2d", &y, &m, &d) != 3) {
    const char *comma = strchr(text, ',');
    if (sscanf(comma ? comma + 1 : text, " %2d %3s %4d", &d, month, &y) != 3) return 0;
    const char *found = strlen(month) == 3 ? strstr(kMonths, month) : nullptr;
    if (!found) return 0;
    m = static_cast<int>(found - kMonths) / 3 + 1;
  }
  if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
  return y * 10000 + m * 100 + d;
}

std::string shortDate(int date) {
  const int m = date / 100 % 100;
  if (m < 1 || m > 12) return "";
  char buf[16];
  snprintf(buf, sizeof buf, "%d %.3s", date % 100, kMonths + (m - 1) * 3);
  return buf;
}

std::string longDate(int date) {
  static const char *const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char *const kNames[] = {"January", "February", "March",     "April",   "May",      "June",
                                       "July",    "August",   "September", "October", "November", "December"};
  const int d = date % 100, m = date / 100 % 100;
  int y = date / 10000;
  if (m < 1 || m > 12) return "";
  static const int kShift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};  // Sakamoto
  if (m < 3) y--;
  const int weekday = (y + y / 4 - y / 100 + y / 400 + kShift[m - 1] + d) % 7;
  return std::string(kDays[weekday]) + " " + std::to_string(d) + " " + kNames[m - 1];
}

}  // namespace feeds
