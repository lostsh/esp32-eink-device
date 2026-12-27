// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "chapter.h"

#include <stdlib.h>
#include <string.h>

#include <algorithm>

namespace reader {

// --- TextStore ---------------------------------------------------------------

static constexpr uint32_t kChunk = 32 * 1024;
static constexpr size_t kMaxChunks = 24;  // 768 KB, about 600 pages kept
static constexpr size_t kMinChunks = 3;

bool TextStore::append(const char *data, size_t size) {
  while (size > 0) {
    const uint32_t used = end_ - dropped_;
    if (used == chunks_.size() * kChunk) {
      char *chunk = chunks_.size() < kMaxChunks ? static_cast<char *>(malloc(kChunk)) : nullptr;
      if (!chunk) {
        if (chunks_.size() < kMinChunks) return false;
        chunk = chunks_.front();
        chunks_.erase(chunks_.begin());
        dropped_ += kChunk;
      }
      chunks_.push_back(chunk);
      continue;
    }
    const uint32_t at = used % kChunk;
    const size_t n = std::min<size_t>(size, kChunk - at);
    memcpy(chunks_.back() + at, data, n);
    data += n;
    size -= n;
    end_ += n;
  }
  return true;
}

void TextStore::clear() {
  for (char *chunk : chunks_) free(chunk);
  chunks_.clear();
  dropped_ = end_ = 0;
}

size_t TextStore::read(uint32_t at, char *out, size_t size) const {
  if (at < dropped_ || at >= end_) return 0;
  size = std::min<size_t>(size, end_ - at);
  for (size_t done = 0; done < size;) {
    const uint32_t from = at - dropped_ + done;
    const size_t n = std::min<size_t>(size - done, kChunk - from % kChunk);
    memcpy(out + done, chunks_[from / kChunk] + from % kChunk, n);
    done += n;
  }
  return size;
}

// --- TextBuilder -------------------------------------------------------------

static constexpr uint32_t kNbsp = 0xA0, kNarrowNbsp = 0x202F;

void TextBuilder::put(uint32_t cp) {
  if (cp == 0x2028 || cp == 0x2029) return lineBreak();
  if ((cp >= 0x2000 && cp <= 0x2006) || cp == 0x205F || cp == 0x3000) cp = ' ';
  if (cp == ' ' || (cp >= '\t' && cp <= '\r')) {
    space_ = content_ && text_.back() != LineBreak;  // "<br>" is often followed by a new line
    return;
  }
  if (cp == 0x2007) cp = kNbsp;
  if (cp >= 0x2008 && cp <= 0x200A) cp = kNarrowNbsp;
  if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || (cp >= 0x200B && cp <= 0x200F) || cp == 0x2060 || cp == 0xFEFF) return;
  if (cp >= 0x300 && cp < 0x370) {
    if (const uint32_t composed = space_ ? 0 : compose(last_, cp)) {
      text_.resize(lastAt_);
      last_ = 0;
      appendUtf8(text_, composed);
    }
    return;
  }
  if (cp >= 0xFB00 && cp <= 0xFB04) {
    static constexpr const char *kLigatures[] = {"ff", "fi", "fl", "ffi", "ffl"};
    for (const char *c = kLigatures[cp - 0xFB00]; *c; c++) visible(*c);
    return;
  }
  if (!content_ && (cp == kNbsp || cp == kNarrowNbsp || cp == 0xAD)) {
    blank_ = true;  // hand-made indent, or empty paragraph used as a gap
    return;
  }
  visible(cp);
}

void TextBuilder::visible(uint32_t cp) {
  const size_t used = text_.size();
  if (used > kMaxParagraph - 32 || (space_ && used > kMaxParagraph - 256)) {
    const Kind kind = kind_;
    const bool italic = italic_, bold = bold_;
    endParagraph();
    continued_ = kind == Body;
    kind_ = kind;
    italic_ = italic;
    bold_ = bold;
  }
  if (!content_) {
    content_ = true;
    if (!marker_.empty()) kind_ = ListItem;
    text_ += marker_;
    marker_.clear();
  }
  if (space_) text_ += ' ';
  space_ = false;
  if (italicOn_ != italic_) text_ += italic_ ? ItalicOn : ItalicOff;
  if (boldOn_ != bold_) text_ += bold_ ? BoldOn : BoldOff;
  italicOn_ = italic_;
  boldOn_ = bold_;
  last_ = cp;
  lastAt_ = text_.size();
  appendUtf8(text_, cp);
}

void TextBuilder::lineBreak() {
  if (!content_) {
    gap_ = gap_ || blank_;
    blank_ = true;
    return;
  }
  space_ = false;
  last_ = 0;
  if (text_.back() == LineBreak || text_.size() > kMaxParagraph - 256) {
    const bool doubled = text_.back() == LineBreak;
    endParagraph();
    gap_ = doubled;
  } else {
    text_ += LineBreak;
  }
}

// A line made only of signs ("* * *", "⁂", "~") separates two scenes.
bool TextBuilder::makeSeparator() {
  static constexpr uint32_t kSigns[] = {'*',    '~',    '#',    '_',    '=',    '-',    '+',    0xB7,
                                        0x2022, 0x2042, 0x2013, 0x2014, 0x25CA, 0x25CF, 0x2605, 0x2606,
                                        0x2665, 0x2666, 0x2726, 0x2736, 0x273D, 0x2756, 0x2766};
  if (text_.size() > 48) return false;
  std::string plain;
  const char *p = text_.data(), *end = p + text_.size();
  while (p < end) {
    const uint32_t cp = nextUtf8(p, end);
    if (cp < ' ') continue;
    if (cp != ' ' && cp != kNbsp && std::find(std::begin(kSigns), std::end(kSigns), cp) == std::end(kSigns))
      return false;
    appendUtf8(plain, cp < 0x2100 ? cp : '*');  // ornaments are not in the font
  }
  text_ = plain;
  return true;
}

void TextBuilder::endParagraph() {
  if (content_) {
    while (text_.size() > 1 && (text_.back() == LineBreak || text_.back() == ' ')) text_.pop_back();
    Kind kind = kind_;
    if (kind == Body) {
      if (continued_)
        kind = Continuation;
      else if (makeSeparator())
        kind = Separator;
      else if (gap_)
        kind = BodyAfterGap;
    }
    commit(kind, text_);
    if (kind_ == ListItem) kind_ = ListText;
    gap_ = false;
  } else if (blank_) {
    gap_ = true;
  }
  text_.clear();
  last_ = 0;
  italicOn_ = boldOn_ = space_ = content_ = blank_ = continued_ = false;
}

void TextBuilder::commit(Kind kind, const std::string &content) {
  const char head = kind, tail = '\n';
  if (!store_.append(&head, 1) || !store_.append(content.data(), content.size()) || !store_.append(&tail, 1))
    failed_ = true;
}

// --- Conversion --------------------------------------------------------------

class Chapter::Converter {
 public:
  virtual ~Converter() = default;
  virtual void feed(const char *data, size_t size) = 0;
  virtual void finish() = 0;
};

class Chapter::XhtmlConverter : public Converter, private Markup::Handler {
 public:
  XhtmlConverter(TextBuilder &out, std::vector<Anchor> anchors, std::vector<Mark> &marks)
      : out_(out), anchors_(std::move(anchors)), marks_(marks) {}
  void feed(const char *data, size_t size) override { markup_.feed(data, size); }
  void finish() override {
    markup_.finish();
    out_.endParagraph();
  }

 private:
  static bool isBlock(const std::string &n) {
    static constexpr const char *kBlocks[] = {
        "p",          "div", "li",   "blockquote", "tr",      "section", "article", "ul",   "ol",
        "dl",         "dt",  "dd",   "header",     "footer",  "aside",   "nav",     "main", "figure",
        "figcaption", "pre", "body", "table",      "address", "caption", "center",  "hr"};
    if (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') return true;
    for (const char *b : kBlocks)
      if (n == b) return true;
    return false;
  }
  static bool isSkipped(const std::string &n) {
    return n == "head" || n == "svg" || n == "math" || n == "audio" || n == "video" || n == "template" || n == "rt";
  }
  static bool isItalic(const std::string &n) {
    return n == "i" || n == "em" || n == "cite" || n == "dfn" || n == "var";
  }

  void onOpen(const Tag &tag) override {
    const std::string &n = tag.name;
    if (!skipped_.empty()) {
      if (n == skipped_) skipDepth_++;
      if (n != "body") return;
      skipped_.clear();  // <head> never closed
    }
    if (isSkipped(n)) {
      skipped_ = n;
      skipDepth_ = 1;
      return;
    }
    const bool block = isBlock(n);
    if (block) out_.endParagraph();
    if (!anchors_.empty()) findAnchor(tag);

    if (block) {
      if (n[0] == 'h' && n.size() == 2 && n != "hr")
        heading_ = n[1] <= '2' ? Title : Subtitle;
      else if (n == "blockquote")
        quotes_++;
      else if (n == "pre")
        pre_ = true;
      else if (n == "ul" || n == "ol") {
        if (lists_ < kMaxLists) numbers_[lists_] = n == "ol" ? 1 : 0;
        lists_++;
      }
      updateKind();
      if (n == "li") {
        // The bullet waits for the first text, which may be inside a <p>.
        int *number = lists_ > 0 && lists_ <= kMaxLists ? &numbers_[lists_ - 1] : nullptr;
        out_.setMarker((number && *number ? std::to_string((*number)++) + "." : "\u2022") + "\u00A0");
      } else if (n == "hr") {
        for (char c : {'*', ' ', '*', ' ', '*'}) out_.put(c);
        out_.endParagraph();
      } else if (n == "p") {
        styleOf(tag, paragraphItalic_, paragraphBold_);
      }
    } else if (n == "br") {
      out_.lineBreak();
    } else if (n == "img" || n == "image") {
      const std::string alt = tag.attribute("alt");
      // A short description is often a file name or an ornament.
      if (alt.size() >= 8 && alt.find('.') == std::string::npos) write("[Image: " + alt.substr(0, 200) + "]");
    } else if (n == "td" || n == "th") {
      out_.put(' ');
    } else if (n == "sup") {
      sups_++;
    } else if (n == "span") {
      bool italic = false, bold = false;
      styleOf(tag, italic, bold);
      if (spans_ < 32) {
        spanItalic_ = (spanItalic_ & ~(1u << spans_)) | static_cast<uint32_t>(italic) << spans_;
        spanBold_ = (spanBold_ & ~(1u << spans_)) | static_cast<uint32_t>(bold) << spans_;
      }
      spans_++;
    } else if (isItalic(n)) {
      italics_++;
    } else if (n == "b" || n == "strong") {
      bolds_++;
    }
    updateStyle();
  }

  void onClose(const std::string &n) override {
    if (!skipped_.empty()) {
      if (n == skipped_ && --skipDepth_ == 0) skipped_.clear();
      return;
    }
    if (isBlock(n)) {
      out_.endParagraph();
      if (n[0] == 'h' && n.size() == 2)
        heading_ = Body;
      else if (n == "blockquote")
        quotes_ -= quotes_ > 0;
      else if (n == "pre")
        pre_ = false;
      else if (n == "ul" || n == "ol")
        lists_ -= lists_ > 0;
      else if (n == "p")
        paragraphItalic_ = paragraphBold_ = false;
      if (n == "li") out_.setMarker("");
      updateKind();
    } else if (n == "sup") {
      sups_ -= sups_ > 0;
    } else if (n == "span") {
      if (spans_ > 0 && --spans_ < 32) spanItalic_ &= ~(1u << spans_), spanBold_ &= ~(1u << spans_);
    } else if (isItalic(n)) {
      italics_ -= italics_ > 0;
    } else if (n == "b" || n == "strong") {
      bolds_ -= bolds_ > 0;
    }
    updateStyle();
  }

  void onText(uint32_t cp) override {
    if (!skipped_.empty()) return;
    if (pre_ && cp == '\n') return out_.lineBreak();
    if (pre_ && cp == ' ') cp = kNbsp;
    if (sups_ > 0 && cp >= '0' && cp <= '9') {
      static constexpr uint16_t kSuperscript[] = {0x2070, 0xB9,   0xB2,   0xB3,   0x2074,
                                                  0x2075, 0x2076, 0x2077, 0x2078, 0x2079};
      cp = kSuperscript[cp - '0'];
    }
    out_.put(cp);
  }

  // Style sheets are not read, but their class names often say the essential.
  static void styleOf(const Tag &tag, bool &italic, bool &bold) {
    std::string s = tag.attribute("class") + " " + tag.attribute("style");
    for (char &c : s) c = lower(c);
    italic = s.find("ital") != std::string::npos && s.find("noital") == std::string::npos;
    bold = s.find("bold") != std::string::npos || s.find("gras") != std::string::npos;
  }

  void findAnchor(const Tag &tag) {
    std::string id = tag.attribute("id");
    if (id.empty() && tag.is("a")) id = tag.attribute("name");
    if (id.empty()) return;
    const uint64_t wanted = hash(id, false);
    for (size_t i = 0; i < anchors_.size(); i++) {
      if (anchors_[i].id != wanted) continue;
      marks_.push_back({anchors_[i].index, out_.position()});
      anchors_.erase(anchors_.begin() + i--);
    }
  }

  void write(const std::string &s) {
    Decoder d;
    for (char c : s) d.feed(static_cast<uint8_t>(c), [this](uint32_t cp) { out_.put(cp); });
  }
  void updateKind() { out_.setKind(heading_ != Body ? heading_ : lists_ > 0 ? ListText : quotes_ > 0 ? Quote : Body); }
  void updateStyle() {
    out_.setStyle(italics_ > 0 || spanItalic_ || paragraphItalic_, bolds_ > 0 || spanBold_ || paragraphBold_);
  }

  static constexpr int kMaxLists = 8;
  TextBuilder &out_;
  std::vector<Anchor> anchors_;
  std::vector<Mark> &marks_;
  Markup markup_{*this};
  std::string skipped_;  // element whose whole contents are ignored
  int skipDepth_ = 0, lists_ = 0, quotes_ = 0, spans_ = 0, sups_ = 0, italics_ = 0, bolds_ = 0;
  int numbers_[kMaxLists] = {};
  uint32_t spanItalic_ = 0, spanBold_ = 0;
  Kind heading_ = Body;
  bool pre_ = false, paragraphItalic_ = false, paragraphBold_ = false;
};

class Chapter::PlainConverter : public Converter {
 public:
  PlainConverter(TextBuilder &out, bool wrapped) : out_(out), wrapped_(wrapped) {}
  void feed(const char *data, size_t size) override {
    for (size_t i = 0; i < size; i++) decoder_.feed(static_cast<uint8_t>(data[i]), [this](uint32_t cp) { put(cp); });
  }
  void finish() override {
    decoder_.flush([this](uint32_t cp) { put(cp); });
    out_.endParagraph();
  }

 private:
  void put(uint32_t cp) {
    if (cp == '\r') return;
    if (cp == '\n') {
      newlines_++;
      indented_ = false;
      return;
    }
    if (newlines_ > 0) {
      if (cp == ' ' || cp == '\t') {
        indented_ = true;
        return;
      }
      const bool dialogue = cp == 0x2014 || cp == 0x2013 || cp == '-';
      if (!wrapped_ || newlines_ > 1 || indented_ || dialogue) {
        out_.endParagraph();
        if (newlines_ > 2) out_.gap();
      } else {
        out_.put(' ');
      }
      newlines_ = 0;
      indented_ = false;
    }
    out_.put(cp);
  }

  TextBuilder &out_;
  Decoder decoder_;
  bool wrapped_, indented_ = false;
  int newlines_ = 0;
};

// --- Chapter -----------------------------------------------------------------

static constexpr size_t kBlock = 4096;
static constexpr uint32_t kMaxSource = 16 * 1024 * 1024;

Chapter::Chapter(std::unique_ptr<Source> source, uint32_t sourceSize, Format format, std::vector<Anchor> anchors)
    : source_(std::move(source)), sourceSize_(sourceSize) {
  if (format == Xhtml)
    converter_.reset(new XhtmlConverter(builder_, std::move(anchors), marks_));
  else
    converter_.reset(new PlainConverter(builder_, format == WrappedText));
}

Chapter::~Chapter() = default;

bool Chapter::pump() {
  if (done_) return false;
  char block[kBlock];
  const size_t n = source_ && consumed_ < kMaxSource ? source_->read(block, sizeof block) : 0;
  if (n > 0) {
    progress_.push_back({store_.end(), consumed_});
    converter_->feed(block, n);
    consumed_ += n;
  } else {
    converter_->finish();
    if (!source_ || source_->failed() || consumed_ >= kMaxSource) {
      const char *note = consumed_ >= kMaxSource ? "[Chapter too long: the rest is not shown.]"
                                                 : "[Damaged file: part of this chapter is unreadable.]";
      builder_.setKind(Body);
      builder_.setStyle(true, false);
      Decoder d;
      for (const char *c = note; *c; c++) d.feed(static_cast<uint8_t>(*c), [this](uint32_t cp) { builder_.put(cp); });
      builder_.endParagraph();
    }
    source_.reset();
    done_ = true;
  }
  if (builder_.failed()) failed_ = done_ = true;
  return !done_;
}

float Chapter::fraction(uint32_t at) const {
  if (done_ && at >= store_.end()) return 1;
  const auto it = std::upper_bound(progress_.begin(), progress_.end(), std::make_pair(at, UINT32_MAX));
  if (it == progress_.begin() || sourceSize_ == 0) return 0;
  const auto &from = *(it - 1);
  const std::pair<uint32_t, uint32_t> to = it == progress_.end() ? std::make_pair(store_.end(), consumed_) : *it;
  float source = from.second;
  if (to.first > from.first)
    source += static_cast<float>(at - from.first) / (to.first - from.first) * (to.second - from.second);
  return std::min(1.f, source / sourceSize_);
}

}  // namespace reader
