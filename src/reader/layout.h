// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Layout: from the text of a chapter to a page of words placed to the pixel.
#include "chapter.h"

namespace reader {

enum Face : uint8_t { Regular, Italic, Bold, Heading, FaceCount };

// Measurements provided by the app from its fonts.
class Metrics {
 public:
  virtual ~Metrics() = default;
  // Advance in pixels, including kerning with `next` (0 if there is none).
  virtual int advance(Face face, uint32_t cp, uint32_t next) const = 0;
  int width = 0, height = 0;         // text area
  int em = 0;                        // body text size
  int lineHeight = 0, baseline = 0;  // body text; baseline from the top of the line
  int titleHeight = 0, titleBaseline = 0;
};

struct Run {
  int16_t x, y;  // y: baseline
  Face face;
  uint16_t at, size;  // in Page::text
};

struct Page {
  uint16_t chapter = 0;
  uint32_t start = 0, end = 0;  // positions in the chapter text
  bool last = false;            // last of the chapter
  int percent = 0;
  int toc = -1;  // current table of contents entry
  std::string text;
  std::vector<Run> runs;
};

class Layout {
 public:
  explicit Layout(const Metrics &metrics) : m_(metrics) {}
  void setFrench(bool french) { french_ = french; }

  // Text needed in memory around a position to lay out from it, or up to it.
  static constexpr uint32_t kReach = 3 * kMaxParagraph;

  // Page starting at the line that contains `start`. Fills start, end, text and runs.
  void build(const TextStore &text, uint32_t start, Page &page);
  // Start of the page that ends right before `end`.
  uint32_t startBefore(const TextStore &text, uint32_t end);

 private:
  struct Glyph {
    uint32_t cp : 24;
    uint32_t face : 8;
    uint16_t at;  // in the paragraph
    uint8_t width;
  };
  struct Line {
    size_t from, to, next;  // `next`: first character of the next line
    int x, width;           // available space
    bool hyphen, justify;
  };

  uint32_t paragraphStart(const TextStore &text, uint32_t at);
  bool load(const TextStore &text, uint32_t start);
  void breakLines();
  Line breakLine(size_t from, int x, int width, bool hyphenate);
  size_t hyphenate(size_t from, size_t overflow, int room) const;
  void place(const Line &line, int top, Page &page) const;
  int hyphenWidth(Face face) const { return m_.advance(face, '-', 0); }
  int lineHeight(Kind kind) const { return kind == Title || kind == Subtitle ? m_.titleHeight : m_.lineHeight; }
  int spaceBetween(Kind above, Kind below) const;
  uint32_t offset(size_t glyph) const { return glyph == 0 ? start_ : start_ + glyphs_[glyph].at; }

  const Metrics &m_;
  bool french_ = true;

  // Loaded paragraph.
  uint32_t start_ = 0, end_ = 0;
  Kind kind_ = Body;
  std::string raw_;
  std::vector<Glyph> glyphs_;
  std::vector<Line> lines_;
};

}  // namespace reader
