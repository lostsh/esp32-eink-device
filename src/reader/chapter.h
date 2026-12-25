// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// A chapter converted on the fly to simple tagged text, kept in a bounded window.
//
// Format: a sequence of paragraphs [kind][UTF-8 contents]['\n']. A position in this text
// points to a place in the book whatever the font size: that is what gets remembered.
#include <memory>
#include <vector>

#include "markup.h"
#include "zip.h"

namespace reader {

enum Kind : char {
  Body = 0x10,
  BodyAfterGap,  // preceded by a gap intended by the author
  Continuation,  // rest of a paragraph too long to be processed at once
  Title,
  Subtitle,
  ListItem,
  ListText,
  Quote,
  Separator,
};
enum Code : char { ItalicOn = 2, ItalicOff, BoldOn, BoldOff, LineBreak = 0x0B };

// Maximum size of a paragraph, including kind and '\n'.
static constexpr uint32_t kMaxParagraph = 8192;

// Text in chunks: appending never copies what exists and the oldest chunks are recycled.
class TextStore {
 public:
  TextStore() = default;
  ~TextStore() { clear(); }
  TextStore(const TextStore &) = delete;
  TextStore &operator=(const TextStore &) = delete;

  bool append(const char *data, size_t size);  // false if memory runs out
  void clear();
  uint32_t begin() const { return dropped_; }
  uint32_t end() const { return end_; }
  // Copies [at, at + size[, limited to what is available.
  size_t read(uint32_t at, char *out, size_t size) const;

 private:
  std::vector<char *> chunks_;
  uint32_t dropped_ = 0, end_ = 0;
};

// Turns a stream of characters and structure hints into paragraphs.
class TextBuilder {
 public:
  explicit TextBuilder(TextStore &store) : store_(store) { text_.reserve(kMaxParagraph + 16); }

  void put(uint32_t cp);
  void lineBreak();
  void endParagraph();
  void gap() { gap_ = true; }
  void setKind(Kind kind) { kind_ = kind; }
  void setMarker(const std::string &marker) { marker_ = marker; }
  void setStyle(bool italic, bool bold) { italic_ = italic, bold_ = bold; }
  // Position of the current paragraph, or of the next one.
  uint32_t position() const { return store_.end(); }
  bool failed() const { return failed_; }

 private:
  void visible(uint32_t cp);
  void commit(Kind kind, const std::string &content);
  bool makeSeparator();

  TextStore &store_;
  std::string text_;
  std::string marker_;  // bullet or number, written with the first character
  Kind kind_ = Body;
  uint32_t last_ = 0;  // last character written, for combining accents
  size_t lastAt_ = 0;
  bool italic_ = false, bold_ = false, italicOn_ = false, boldOn_ = false;
  bool space_ = false, content_ = false, blank_ = false, gap_ = false, continued_ = false, failed_ = false;
};

class Chapter {
 public:
  enum Format { Xhtml, Text, WrappedText };  // WrappedText: lines cut at a fixed width
  struct Anchor {
    uint64_t id;     // hash of the id attribute
    uint32_t index;  // entry number in the table of contents
  };
  struct Mark {
    uint32_t index, at;
  };

  // `sourceSize`: announced size, to locate a position in the chapter.
  Chapter(std::unique_ptr<Source> source, uint32_t sourceSize, Format format, std::vector<Anchor> anchors);
  ~Chapter();

  // Converts one block. False when the chapter is finished.
  bool pump();
  bool done() const { return done_; }
  bool failed() const { return failed_; }
  const TextStore &text() const { return store_; }
  // Fraction of the chapter located before `at`, from 0 to 1.
  float fraction(uint32_t at) const;
  const std::vector<Mark> &marks() const { return marks_; }  // anchors met

 private:
  class Converter;
  class XhtmlConverter;
  class PlainConverter;

  std::unique_ptr<Source> source_;
  TextStore store_;
  TextBuilder builder_{store_};
  std::vector<Mark> marks_;
  std::unique_ptr<Converter> converter_;
  std::vector<std::pair<uint32_t, uint32_t>> progress_;  // (position, source bytes read)
  uint32_t sourceSize_, consumed_ = 0;
  bool done_ = false, failed_ = false;
};

}  // namespace reader
