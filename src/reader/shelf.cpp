// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "shelf.h"

#include <stdio.h>
#include <stdlib.h>

#include <algorithm>

#include "hal/storage.h"
#include "text.h"

namespace reader {

static constexpr char kFile[] = "/cache/reader.txt";
static constexpr size_t kMaxEntries = 100, kMaxBooks = 500;

// One line per book: numbers, then path, title and author separated by tabs.
void Shelf::load() {
  entries_.clear();
  std::string data;
  if (!storage::read(kFile, data)) return;
  for (size_t at = 0; at < data.size() && entries_.size() < kMaxEntries;) {
    size_t end = data.find('\n', at);
    if (end == std::string::npos) end = data.size();
    const std::string line = data.substr(at, end - at);
    at = end + 1;

    std::vector<std::string> fields;
    for (size_t from = 0; from <= line.size();) {
      size_t tab = line.find('\t', from);
      if (tab == std::string::npos) tab = line.size();
      fields.push_back(line.substr(from, tab - from));
      from = tab + 1;
    }
    if (fields.size() != 8 || fields[5].empty() || fields[5][0] != '/') continue;
    Progress p;
    p.fileSize = strtoul(fields[0].c_str(), nullptr, 10);
    p.chapter = strtoul(fields[1].c_str(), nullptr, 10);
    p.position = strtoul(fields[2].c_str(), nullptr, 10);
    p.size = std::min(2ul, strtoul(fields[3].c_str(), nullptr, 10));
    p.percent = std::min(100ul, strtoul(fields[4].c_str(), nullptr, 10));
    p.path = fields[5];
    p.title = fields[6];
    p.author = fields[7];
    entries_.push_back(p);
  }
}

bool Shelf::remember(const Progress &progress) {
  const Progress copy = progress;
  entries_.erase(
      std::remove_if(entries_.begin(), entries_.end(), [&](const Progress &p) { return p.path == copy.path; }),
      entries_.end());
  entries_.insert(entries_.begin(), copy);
  if (entries_.size() > kMaxEntries) entries_.pop_back();

  std::string out;
  for (const Progress &p : entries_) {
    char numbers[64];
    snprintf(numbers, sizeof numbers, "%lu\t%u\t%lu\t%d\t%d\t", static_cast<unsigned long>(p.fileSize), p.chapter,
             static_cast<unsigned long>(p.position), p.size, p.percent);
    out += numbers + p.path + '\t' + p.title + '\t' + p.author + '\n';
  }
  return storage::write(kFile, out);
}

Progress Shelf::find(const std::string &path, uint32_t fileSize) const {
  Progress fresh;
  fresh.path = path;
  fresh.fileSize = fileSize;
  if (!entries_.empty()) fresh.size = entries_[0].size;
  for (const Progress &p : entries_) {
    if (p.path != path) continue;
    if (p.fileSize == fileSize) return p;
    fresh.size = p.size;
  }
  return fresh;
}

static std::string extension(const std::string &name) {
  const size_t dot = name.rfind('.');
  std::string ext = dot == std::string::npos ? "" : name.substr(dot + 1);
  for (char &c : ext) c = lower(c);
  return ext;
}

// Sort key: without case or accents, so that "Émile" goes with the E's.
static std::string sortKey(const std::string &title) {
  static constexpr char kPlain[] = "aaaaaaaceeeeiiiidnooooo*ouuuuypsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
  std::string key;
  const char *p = title.data(), *end = p + title.size();
  while (p < end) {
    const uint32_t cp = nextUtf8(p, end);
    if (cp >= 0xC0 && cp <= 0xFF)
      key += kPlain[cp - 0xC0];
    else if (cp < 0x80)
      key += lower(static_cast<char>(cp));
    else
      appendUtf8(key, cp);
  }
  return key;
}

std::vector<ShelfItem> Shelf::books() const {
  std::vector<ShelfItem> out;
  std::vector<storage::Entry> entries;
  for (const char *directory : {"/books", ""}) {
    storage::list(*directory ? directory : "/", entries);
    for (const storage::Entry &e : entries) {
      const std::string ext = extension(e.name);
      // "._book.epub": duplicates left by macOS.
      if (e.directory || e.name[0] == '.' || (ext != "epub" && ext != "txt") || out.size() >= kMaxBooks) continue;
      ShelfItem item;
      item.path = std::string(directory) + "/" + e.name;
      item.progress = nullptr;
      for (const Progress &p : entries_)
        if (p.path == item.path && p.fileSize == e.size) item.progress = &p;
      if (item.progress) {
        item.title = item.progress->title;
        item.detail = item.progress->author;
      } else {
        item.title = e.name.substr(0, e.name.size() - ext.size() - 1);
        std::replace(item.title.begin(), item.title.end(), '_', ' ');
      }
      if (item.detail.empty()) item.detail = ext == "txt" ? "Text" : "EPUB";
      out.push_back(std::move(item));
    }
  }
  std::vector<std::pair<std::string, size_t>> order;
  for (size_t i = 0; i < out.size(); i++) {
    char rank[8] = "";
    // A finished book becomes an ordinary book again.
    const Progress *p = out[i].progress;
    if (p && p->percent < 100) snprintf(rank, sizeof rank, "\x01%03u", static_cast<unsigned>(p - entries_.data()));
    order.push_back({rank + (*rank ? "" : sortKey(out[i].title)), i});
  }
  std::sort(order.begin(), order.end());
  std::vector<ShelfItem> sorted;
  for (const auto &o : order) sorted.push_back(std::move(out[o.second]));
  return sorted;
}

}  // namespace reader
