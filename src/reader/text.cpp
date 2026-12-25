// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <stdlib.h>
#include <string.h>

#include <vector>

namespace reader {

char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

uint64_t hash(const std::string &s, bool fold) {
  uint64_t h = 0xcbf29ce484222325ULL;
  for (char c : s) h = (h ^ static_cast<uint8_t>(fold ? lower(c) : c)) * 0x100000001b3ULL;
  return h;
}

void appendUtf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
    return;
  }
  if (cp < 0x800) {
    out += static_cast<char>(0xC0 | cp >> 6);
  } else {
    if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | cp >> 12);
    } else {
      out += static_cast<char>(0xF0 | cp >> 18);
      out += static_cast<char>(0x80 | (cp >> 12 & 0x3F));
    }
    out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
  }
  out += static_cast<char>(0x80 | (cp & 0x3F));
}

uint32_t nextUtf8(const char *&p, const char *end) {
  const uint8_t b = *p++;
  if (b < 0xC0) return b;
  const int more = b < 0xE0 ? 1 : b < 0xF0 ? 2 : 3;
  uint32_t cp = b & (0x3F >> more);
  for (int i = 0; i < more && p < end; i++) cp = cp << 6 | (*p++ & 0x3F);
  return cp;
}

uint32_t Decoder::value() const {
  uint32_t cp = pending_[0] & (0x7F >> need_);
  for (int i = 1; i < need_; i++) cp = cp << 6 | (pending_[i] & 0x3F);
  static constexpr uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
  return cp < kMin[need_] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000) ? 0 : cp;
}

uint32_t fromWindows1252(uint8_t b) {
  static constexpr uint16_t kHigh[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                         0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
                                         0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                         0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
  return b >= 0x80 && b < 0xA0 ? kHigh[b - 0x80] : b;
}

uint32_t entity(const std::string &name) {
  if (name.size() > 1 && name[0] == '#') {
    const bool hex = name[1] == 'x' || name[1] == 'X';
    char *end;
    const unsigned long v = strtoul(name.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
    if (*end || v == 0 || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000)) return 0;
    return v < 0x100 ? fromWindows1252(v) : v;
  }
  // Latin-1, in code order from U+00A0.
  static constexpr char kLatin1[] =
      "nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo not shy reg macr deg plusmn sup2 sup3 acute "
      "micro para middot cedil sup1 ordm raquo frac14 frac12 frac34 iquest Agrave Aacute Acirc Atilde Auml Aring AElig "
      "Ccedil Egrave Eacute Ecirc Euml Igrave Iacute Icirc Iuml ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times "
      "Oslash "
      "Ugrave Uacute Ucirc Uuml Yacute THORN szlig agrave aacute acirc atilde auml aring aelig ccedil egrave eacute "
      "ecirc euml igrave iacute icirc iuml eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave uacute "
      "ucirc "
      "uuml yacute thorn yuml ";
  uint32_t cp = 0xA0;
  for (const char *p = kLatin1; *p; cp++) {
    const char *space = strchr(p, ' ');
    if (name.compare(0, std::string::npos, p, space - p) == 0) return cp;
    p = space + 1;
  }
  static constexpr struct {
    const char *name;
    uint16_t cp;
  } kOthers[] = {{"amp", '&'},       {"lt", '<'},        {"gt", '>'},        {"quot", '"'},      {"apos", '\''},
                 {"OElig", 0x152},   {"oelig", 0x153},   {"Scaron", 0x160},  {"scaron", 0x161},  {"Yuml", 0x178},
                 {"fnof", 0x192},    {"ensp", ' '},      {"emsp", ' '},      {"thinsp", 0x202F}, {"zwnj", 0x200C},
                 {"zwj", 0x200D},    {"ndash", 0x2013},  {"mdash", 0x2014},  {"lsquo", 0x2018},  {"rsquo", 0x2019},
                 {"sbquo", 0x201A},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"bdquo", 0x201E},  {"dagger", 0x2020},
                 {"Dagger", 0x2021}, {"bull", 0x2022},   {"hellip", 0x2026}, {"permil", 0x2030}, {"prime", 0x2032},
                 {"Prime", 0x2033},  {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"euro", 0x20AC},   {"trade", 0x2122},
                 {"minus", 0x2212}};
  for (const auto &e : kOthers)
    if (name == e.name) return e.cp;
  return 0;
}

uint32_t compose(uint32_t base, uint32_t mark) {
  static constexpr struct {
    uint16_t mark;
    const char *bases;
    uint16_t composed[16];
  } kMarks[] = {
      {0x300, "AEIOUaeiou", {0xC0, 0xC8, 0xCC, 0xD2, 0xD9, 0xE0, 0xE8, 0xEC, 0xF2, 0xF9}},
      {0x301, "AEIOUYaeiouy", {0xC1, 0xC9, 0xCD, 0xD3, 0xDA, 0xDD, 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xFD}},
      {0x302, "AEIOUaeiou", {0xC2, 0xCA, 0xCE, 0xD4, 0xDB, 0xE2, 0xEA, 0xEE, 0xF4, 0xFB}},
      {0x303, "ANOano", {0xC3, 0xD1, 0xD5, 0xE3, 0xF1, 0xF5}},
      {0x308, "AEIOUaeiouy", {0xC4, 0xCB, 0xCF, 0xD6, 0xDC, 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xFF}},
      {0x30C, "CSZcsz", {0x10C, 0x160, 0x17D, 0x10D, 0x161, 0x17E}},
      {0x327, "CSTcst", {0xC7, 0x15E, 0x162, 0xE7, 0x15F, 0x163}},
  };
  if (base == 0 || base > 0x7F) return 0;
  for (const auto &m : kMarks) {
    if (m.mark != mark) continue;
    const char *at = strchr(m.bases, static_cast<int>(base));
    return at ? m.composed[at - m.bases] : 0;
  }
  return 0;
}

static int hexDigit(char c) {
  c = lower(c);
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

std::string resolvePath(const std::string &base, const std::string &href, std::string *fragment) {
  const size_t mark = href.find('#');
  std::string path = href.substr(0, mark), decoded;
  if (fragment) *fragment = mark == std::string::npos ? "" : href.substr(mark + 1);
  if (path.empty()) return base;
  if (path[0] != '/') path = base.substr(0, base.rfind('/') + 1) + path;  // npos + 1 = 0
  for (size_t i = 0; i < path.size(); i++) {
    if (path[i] == '%' && i + 2 < path.size() && hexDigit(path[i + 1]) >= 0 && hexDigit(path[i + 2]) >= 0) {
      decoded += static_cast<char>(hexDigit(path[i + 1]) << 4 | hexDigit(path[i + 2]));
      i += 2;
    } else {
      decoded += path[i] == '\\' ? '/' : path[i];
    }
  }
  std::vector<std::string> parts;
  for (size_t at = 0; at <= decoded.size();) {
    size_t slash = decoded.find('/', at);
    if (slash == std::string::npos) slash = decoded.size();
    const std::string part = decoded.substr(at, slash - at);
    at = slash + 1;
    if (part == "..") {
      if (!parts.empty()) parts.pop_back();
    } else if (!part.empty() && part != ".") {
      parts.push_back(part);
    }
  }
  std::string out;
  for (const std::string &part : parts) out += (out.empty() ? "" : "/") + part;
  return out;
}

}  // namespace reader
