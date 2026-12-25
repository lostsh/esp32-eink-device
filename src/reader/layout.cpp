// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"

#include <algorithm>

#include "hyphen.h"

namespace reader {

static constexpr uint32_t kSoftHyphen = 0xAD;

static bool isHeading(Kind k) { return k == Title || k == Subtitle; }
static bool isCentered(Kind k) { return isHeading(k) || k == Separator; }

uint32_t Layout::paragraphStart(const TextStore &text, uint32_t at) {
  const uint32_t from = at - std::min(at - text.begin(), kMaxParagraph);
  raw_.resize(at - from);
  if (at > from) raw_.resize(text.read(from, &raw_[0], raw_.size()));
  const size_t end = raw_.rfind('\n');
  return end == std::string::npos ? from : from + end + 1;
}

bool Layout::load(const TextStore &text, uint32_t start) {
  raw_.resize(kMaxParagraph);
  raw_.resize(text.read(start, &raw_[0], raw_.size()));
  const size_t end = raw_.find('\n');
  if (end == std::string::npos || end == 0) return false;
  start_ = start;
  end_ = start + end + 1;
  kind_ = static_cast<Kind>(raw_[0]);

  glyphs_.clear();
  const char *p = raw_.data() + 1, *stop = raw_.data() + end;
  bool italic = false, bold = false;
  while (p < stop) {
    const uint16_t at = p - raw_.data();
    const uint32_t cp = nextUtf8(p, stop);
    if (cp == ItalicOn || cp == ItalicOff)
      italic = cp == ItalicOn;
    else if (cp == BoldOn || cp == BoldOff)
      bold = cp == BoldOn;
    else
      glyphs_.push_back({cp,
                         static_cast<uint32_t>(isHeading(kind_) ? Heading
                                               : bold           ? Bold
                                               : italic         ? Italic
                                                                : Regular),
                         at, 0});
  }
  for (size_t i = 0; i < glyphs_.size(); i++) {
    Glyph &g = glyphs_[i];
    if (g.cp == kSoftHyphen || g.cp == LineBreak) continue;
    const bool kerned = i + 1 < glyphs_.size() && glyphs_[i + 1].face == g.face;
    g.width = std::max(1, std::min(255, m_.advance(static_cast<Face>(g.face), g.cp,
                                                   kerned ? static_cast<uint32_t>(glyphs_[i + 1].cp) : 0)));
  }
  breakLines();
  return true;
}

void Layout::breakLines() {
  int left = 0, right = 0, indent = 0;
  // Intended line breaks: verse or address, neither to be cut nor stretched.
  const bool verse = std::any_of(glyphs_.begin(), glyphs_.end(), [](const Glyph &g) { return g.cp == LineBreak; });
  if (kind_ == Body && !verse) indent = m_.em * 5 / 4;
  if (kind_ == ListItem || kind_ == ListText) left = m_.em * 5 / 4;
  if (kind_ == ListItem) indent = -m_.em * 3 / 4;
  if (kind_ == Quote) left = right = m_.em * 5 / 4;

  lines_.clear();
  int hyphens = 0;  // consecutive hyphenations
  for (size_t at = 0; at < glyphs_.size();) {
    const int x = left + (at == 0 ? indent : 0);
    lines_.push_back(breakLine(at, x, m_.width - right - x, hyphens < 2 && !verse && !isCentered(kind_)));
    if (verse) lines_.back().justify = false;
    hyphens = lines_.back().hyphen ? hyphens + 1 : 0;
    at = lines_.back().next;
  }
}

// French punctuation: a space that should have been non-breaking must not push "!" to the next line.
static bool sticksToPrevious(uint32_t cp) { return cp == '!' || cp == '?' || cp == ';' || cp == ':' || cp == 0xBB; }

Layout::Line Layout::breakLine(size_t from, int x, int width, bool hyphenate) {
  size_t cut = 0, next = 0;  // best break known
  int cutUsed = 0, cutSpaces = 0, used = 0, spaces = 0;
  for (size_t i = from; i < glyphs_.size(); i++) {
    const uint32_t cp = glyphs_[i].cp;
    const uint32_t after = i + 1 < glyphs_.size() ? static_cast<uint32_t>(glyphs_[i + 1].cp) : 0;
    if (cp == LineBreak) return {from, i, i + 1, x, width, false, false};
    if (cp == ' ') {
      const uint32_t before = i > from ? static_cast<uint32_t>(glyphs_[i - 1].cp) : 0;
      const bool speech = i == from + 1 && (before == 0x2014 || before == 0x2013);  // dialogue dash
      if (i > from && !speech && before != 0xAB && !sticksToPrevious(after)) {
        cut = i;
        next = i + 1;
        cutUsed = used;
        cutSpaces = spaces;
      }
      used += glyphs_[i].width;
      spaces++;
      continue;
    }
    if (used + glyphs_[i].width > width) {
      const int slack = width - cutUsed;
      if (hyphenate && (cut == 0 || slack > std::max(1, cutSpaces) * m_.em / 5)) {
        const size_t split = this->hyphenate(std::max(from, next), i, width - used);
        if (split > 0) return {from, split, split, x, width, true, true};
      }
      if (cut > 0) return {from, cut, next, x, width, false, true};
      const size_t end = std::max(i, from + 1);  // word longer than the line
      return {from, end, end, x, width, false, false};
    }
    used += glyphs_[i].width;
    const bool dash = cp == '-' || cp == 0x2013 || cp == 0x2014 || cp == '/';
    const bool liaison = i >= from + 2 && glyphs_[i - 2].cp == '-';  // "demanda-t-elle": never after the t
    if (dash && !liaison && i > from && isWordLetter(glyphs_[i - 1].cp) && isWordLetter(after)) {
      cut = next = i + 1;
      cutUsed = used;
      cutSpaces = spaces;
    }
  }
  return {from, glyphs_.size(), glyphs_.size(), x, width, false, false};
}

// Looks for where to break the word that overflows at `overflow`. `room`: space left before that character.
size_t Layout::hyphenate(size_t from, size_t overflow, int room) const {
  size_t begin = overflow, end = overflow;
  const auto inWord = [this](size_t i) { return glyphs_[i].cp == kSoftHyphen || isWordLetter(glyphs_[i].cp); };
  while (begin > from && end - begin <= kMaxHyphenWord && inWord(begin - 1)) begin--;
  while (end < glyphs_.size() && end - begin <= kMaxHyphenWord && inWord(end)) end++;
  if (begin == end || end - begin > kMaxHyphenWord) return 0;

  uint32_t word[kMaxHyphenWord];
  bool cuts[kMaxHyphenWord];
  bool soft = false;  // the publisher marked the breaks
  for (size_t i = begin; i < end; i++) {
    word[i - begin] = glyphs_[i].cp;
    soft = soft || glyphs_[i].cp == kSoftHyphen;
  }
  if (soft) {
    for (size_t i = 0; i < end - begin; i++) cuts[i] = i > 0 && word[i - 1] == kSoftHyphen;
  } else if (french_) {
    hyphenateFrench(word, end - begin, cuts);
  } else {
    return 0;
  }
  for (size_t i = overflow; i > begin; i--) {
    if (i < overflow) room += glyphs_[i].width;
    if (i < end && cuts[i - begin] && hyphenWidth(static_cast<Face>(glyphs_[i - 1].face)) <= room) return i;
  }
  return 0;
}

int Layout::spaceBetween(Kind above, Kind below) const {
  const auto around = [this](Kind k, bool before) {
    switch (k) {
      case Title:
        return before ? m_.lineHeight * 3 / 2 : m_.lineHeight;
      case Subtitle:
        return before ? m_.lineHeight : m_.lineHeight / 2;
      case BodyAfterGap:
        return before ? m_.lineHeight : 0;
      case Separator:
        return m_.lineHeight / 2;
      default:
        return 0;
    }
  };
  if (isHeading(above) && isHeading(below)) return m_.lineHeight / 4;
  const bool quoteEdge = (above == Quote) != (below == Quote);
  return std::max({around(above, false), around(below, true), quoteEdge ? m_.lineHeight / 2 : 0});
}

void Layout::build(const TextStore &text, uint32_t start, Page &page) {
  page.text.clear();
  page.runs.clear();
  page.start = page.end = start;
  if (start < text.begin() || start >= text.end()) return;

  // Headings at the bottom of the page: they move to the next one if nothing follows them.
  uint32_t headingStart = 0;
  size_t headingRuns = 0, headingText = 0;
  int bottom = 0, below = 0;  // `below`: lines placed under the last heading
  bool heading = false;
  Kind above = Body;

  for (uint32_t at = paragraphStart(text, start); at < text.end() && load(text, at); at = end_) {
    const int height = lineHeight(kind_);
    const bool first = bottom == 0;
    int top = first ? 0 : bottom + spaceBetween(above, kind_);
    if (isHeading(kind_) && !(heading && below == 0)) {
      heading = !first;
      headingStart = start_;
      headingRuns = page.runs.size();
      headingText = page.text.size();
      below = 0;
    }
    for (const Line &line : lines_) {
      const uint32_t next = line.next < glyphs_.size() ? offset(line.next) : end_;
      if (next <= start) continue;
      if (bottom > 0 && top + height > m_.height) {
        if (heading && below < 2) {
          page.end = headingStart;
          page.runs.resize(headingRuns);
          page.text.resize(headingText);
        }
        return;
      }
      if (bottom == 0) page.start = offset(line.from);
      place(line, top, page);
      top += height;
      bottom = top;
      page.end = next;
      if (!isHeading(kind_)) below++;
    }
    if (bottom > 0) above = kind_;
    if (!isHeading(kind_) && below > 0) heading = false;
  }
}

uint32_t Layout::startBefore(const TextStore &text, uint32_t end) {
  uint32_t best = end;
  int total = 0;
  Kind below = Body;
  while (best > text.begin()) {
    if (!load(text, paragraphStart(text, best - 1))) break;
    const int height = lineHeight(kind_);
    bool lastLine = true;
    for (size_t i = lines_.size(); i-- > 0;) {
      const uint32_t at = offset(lines_[i].from);
      if (at >= end) continue;
      const int add = height + (lastLine && total > 0 ? spaceBetween(kind_, below) : 0);
      if (total > 0 && total + add > m_.height) return best;
      total += add;
      best = at;
      lastLine = false;
    }
    if (best > start_) best = start_;
    below = kind_;
  }
  return best;
}

void Layout::place(const Line &line, int top, Page &page) const {
  const bool centered = isCentered(kind_);
  const int baseline = top + (isHeading(kind_) ? m_.titleBaseline : m_.baseline);
  // Trailing spaces do not count.
  size_t to = line.to;
  while (to > line.from && glyphs_[to - 1].cp == ' ') to--;
  if (to == line.from) return;

  int used = line.hyphen ? hyphenWidth(static_cast<Face>(glyphs_[to - 1].face)) : 0, spaces = 0;
  size_t firstSpace = line.from;  // the space of a dialogue dash keeps its width
  if (glyphs_[line.from].cp == 0x2014 || glyphs_[line.from].cp == 0x2013) firstSpace += 2;
  for (size_t i = line.from; i < to; i++) {
    used += glyphs_[i].width;
    spaces += glyphs_[i].cp == ' ' && i >= firstSpace;
  }
  int extra = std::max(0, line.width - used);
  int x = line.x;
  if (centered) x += extra / 2;
  // Better a short line than gaps between words.
  if (centered || !line.justify || spaces == 0 || extra > spaces * m_.em) extra = spaces = 0;

  bool open = false;
  for (size_t i = line.from; i < to; i++) {
    const Glyph &g = glyphs_[i];
    if (g.cp == ' ') {
      x += g.width;
      if (spaces > 0 && i >= firstSpace) {
        const int share = extra / spaces;
        x += share;
        extra -= share;
        spaces--;
      }
      open = false;
      continue;
    }
    if (g.cp == kSoftHyphen) continue;
    if (!open || page.runs.back().face != g.face)
      page.runs.push_back({static_cast<int16_t>(x), static_cast<int16_t>(baseline), static_cast<Face>(g.face),
                           static_cast<uint16_t>(page.text.size()), 0});
    open = true;
    const size_t before = page.text.size();
    appendUtf8(page.text, g.cp);
    page.runs.back().size += page.text.size() - before;
    x += g.width;
  }
  if (line.hyphen && open) {
    page.text += '-';
    page.runs.back().size++;
  }
}

}  // namespace reader
