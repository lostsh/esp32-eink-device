// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Books on the card and reading progress, kept in /cache/reader.txt.
#include <stdint.h>

#include <string>
#include <vector>

namespace reader {

struct Progress {
  std::string path;
  uint32_t fileSize = 0;  // if the file changes, the position no longer means anything
  uint16_t chapter = 0;
  uint32_t position = 0;  // in the chapter text, independent of the font size
  int size = 1;           // font size, 0 to 2
  int percent = 0;
  std::string title, author;
};

struct ShelfItem {
  std::string path;
  const Progress *progress;  // nullptr if the book was never opened
  std::string title, detail;
};

class Shelf {
 public:
  void load();
  // Books from /books then from the root: started ones first (most recent on top), then by title.
  // The pointers are valid until the next remember().
  std::vector<ShelfItem> books() const;
  // Known progress, otherwise a new one with the last chosen size.
  Progress find(const std::string &path, uint32_t fileSize) const;
  // Moves this book to the top and writes to the card. False if the write fails.
  bool remember(const Progress &progress);

 private:
  std::vector<Progress> entries_;  // most recent to oldest
};

}  // namespace reader
