// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "articles.h"

#include <stdio.h>

#include <algorithm>

#include "hal/storage.h"
#include "parse.h"
#include "reader/text.h"

namespace feeds {

static constexpr char kFolder[] = "/cache/articles";

static std::string fileName(const Item &item) {
  char name[24];
  snprintf(name, sizeof name, "%016llx.html", static_cast<unsigned long long>(reader::hash(item.url, false)));
  return name;
}

static std::string path(const Item &item) { return std::string(kFolder) + "/" + fileName(item); }

static const Item *sameItem(const Section &section, const Item &item) {
  for (const Item &i : section.items)
    if (i.url == item.url) return &i;
  return nullptr;
}

void shorten(std::string &html) {
  if (html.size() > kMaxArticle) html.resize(kMaxArticle);
  const size_t tag = html.rfind('<'), space = html.find_last_of(" \n>");
  // Not in the middle of a tag, nor of a character.
  if (tag != std::string::npos && html.find('>', tag) == std::string::npos)
    html.resize(tag);
  else if (space != std::string::npos)
    html.resize(space + 1);
  html += "</pre><p><b>[Article too long: the rest is on the site.]</b></p>";
}

uint32_t textVersion(const std::string &text) {
  const uint64_t h = reader::hash(text, false);
  return static_cast<uint32_t>(h ^ h >> 32) | 1;
}

// Characters missing from the reading fonts would appear as boxes: replaced if they have an equivalent, otherwise
// removed. Also makes the text valid UTF-8.
static std::string printable(const std::string &html) {
  static constexpr struct {
    uint16_t cp;
    const char *text;
  } kSame[] = {{0x1D52, "\u00BA"}, {0x2190, "&lt;-"}, {0x2192, "-&gt;"},  {0x21D2, "=&gt;"},  {0x2194, "&lt;-&gt;"},
               {0x2260, "!="},     {0x2264, "&lt;="}, {0x2265, "&gt;="},  {0x2248, "~"},      {0x2500, "-"},
               {0x2501, "-"},      {0x2502, "|"},     {0x2503, "|"},      {0x25CF, "\u2022"}, {0x2713, "x"},
               {0x2714, "x"},      {0x2705, "x"},     {0x25AA, "\u2022"}, {0x25CB, "\u2022"}};
  std::string out;
  out.reserve(html.size());
  const auto put = [&](uint32_t cp) {
    const bool inFont = cp < 0x180 || (cp >= 0x300 && cp < 0x370) || (cp >= 0x2000 && cp < 0x2070) || cp == 0x20AC ||
                        cp == 0x2116 || cp == 0x2122 || cp == 0x2212 || (cp >= 0x218 && cp < 0x21C) ||
                        (cp >= 0x2070 && cp < 0x207A) || (cp >= 0xFB00 && cp < 0xFB05);
    if (inFont) return reader::appendUtf8(out, cp);
    for (const auto &s : kSame)
      if (cp == s.cp) out += s.text;
    if (cp >= 0x2504 && cp < 0x2580) out += '+';  // corners of a table or of a tree
  };
  reader::Decoder decoder;
  for (const char c : html) decoder.feed(static_cast<uint8_t>(c), put);
  decoder.flush(put);
  return out;
}

static bool onCard(const Item &item) { return storage::open(path(item)) != nullptr; }

static bool save(Item &item, uint32_t version, const std::string &html) {
  if (!storage::write(path(item), printable(html))) return false;
  item.text = version;
  return true;
}

void keepText(Item &item, const Section &before, const std::string &html) {
  const Item *old = sameItem(before, item);
  const uint32_t version = textVersion(html);
  item.text = old ? old->text : 0;
  if (item.text != version || !onCard(item)) save(item, version, html);
}

void keepAlerts(Section &alerts, const Section &before,
                const std::function<bool(const Item &, std::string &)> &download) {
  int failures = 0;  // one may come from the alert, two from the network
  for (Item &item : alerts.items) {
    const Item *old = sameItem(before, item);
    const uint32_t version = item.text;
    item.text = old ? old->text : 0;
    if (failures == 2 || alertUrl(item).empty() || (item.text == version && onCard(item))) continue;
    std::string html;
    if (!download(item, html) || !save(item, version, html)) failures++;
  }
}

bool readText(const Item &item, std::string &html) {
  // Some characters take up to three times more room once replaced.
  return item.text && storage::read(path(item), html, 4 * kMaxArticle) && !html.empty();
}

void removeOldTexts(const Dashboard &d) {
  std::vector<std::string> kept;
  for (const Section *s : {&d.alerts, &d.exploited, &d.lobsters, &d.linuxfr})
    for (const Item &i : s->items)
      if (i.text) kept.push_back(fileName(i));
  std::vector<storage::Entry> files;
  storage::list(kFolder, files);
  for (const storage::Entry &f : files)
    if (!f.directory && std::find(kept.begin(), kept.end(), f.name) == kept.end())
      storage::remove(std::string(kFolder) + "/" + f.name);
}

}  // namespace feeds
