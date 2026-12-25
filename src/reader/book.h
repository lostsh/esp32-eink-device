// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// An open book, EPUB or TXT: chapter list, table of contents, title.
#include "chapter.h"

namespace reader {

struct TocEntry {
  uint16_t chapter;
  uint8_t level;
  uint32_t title;   // position in Book::titles_
  uint64_t anchor;  // hash of the anchor, 0 for the start of the chapter
};

class Book {
 public:
  explicit Book(const std::string &path);
  ~Book();

  // Advances the opening by one block. False when finished, see error().
  bool step();
  const char *error() const { return error_; }  // nullptr if all is well

  const std::string &title() const { return title_; }
  const std::string &author() const { return author_; }
  uint32_t fileSize() const { return fileSize_; }
  bool isText() const { return isText_; }  // TXT: no real chapters
  bool french() const { return french_; }

  size_t chapterCount() const { return spine_.size(); }
  std::unique_ptr<Chapter> openChapter(size_t index) const;
  // Progress in the book, from 0 to 100.
  int percent(size_t chapter, float fraction) const;

  const std::vector<TocEntry> &toc() const { return toc_; }
  const char *tocTitle(size_t index) const { return titles_.c_str() + toc_[index].title; }

 private:
  class Parser;
  class ContainerParser;
  class ProtectionParser;
  class PackageParser;
  class NavParser;
  class NcxParser;

  struct Item {
    int entry;             // in the archive, -1 for a TXT
    uint32_t begin, size;  // `begin`: position in a TXT
    uint64_t before;       // total of the previous sizes
  };

  bool fail(const char *message);
  bool stepText();
  void examine(const std::string &sample);
  bool stepEpub();
  bool open(const std::string &path, Parser *parser);
  void addToc(const std::string &href, const std::string &title, int level);
  void finishSpine();
  void finishToc();

  std::shared_ptr<storage::File> file_;
  std::unique_ptr<Zip> zip_;
  std::unique_ptr<Source> source_;  // internal file being read
  std::unique_ptr<Parser> parser_;
  uint32_t parsed_ = 0;
  enum { Directory, Container, Protection, Package, Contents } stage_ = Directory;

  std::string packagePath_, contentsPath_, ncxPath_;
  std::vector<Item> spine_;
  std::vector<uint16_t> chapterOfEntry_;
  std::vector<TocEntry> toc_;
  std::string titles_;  // titles of the table, separated by '\0': a single memory block
  uint64_t total_ = 0;

  std::string title_, author_, language_, fileName_;
  uint32_t fileSize_ = 0;
  bool isText_, wrapped_ = false, french_ = true, protected_ = false;
  const char *error_ = nullptr;
};

}  // namespace reader
