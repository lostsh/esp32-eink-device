// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "book.h"

#include <algorithm>
#include <string.h>

namespace reader {

static constexpr size_t kBlock = 4096;
static constexpr uint32_t kMaxMetadata = 4 * 1024 * 1024;  // OPF or table of contents
static constexpr size_t kMaxToc = 2000, kMaxTitle = 160;
static constexpr uint32_t kTextPart = 128 * 1024;
static constexpr uint16_t kNoChapter = 0xFFFF;

static constexpr char kNotEpub[] = "This file is not a readable EPUB: it is damaged or incomplete.";
static constexpr char kProtected[] = "This book is protected by DRM. It cannot be read here.";

// Single-line text, spaces collapsed, cut on a whole character.
class Line {
 public:
  void put(uint32_t cp) {
    if (cp == ' ' || cp == '\n' || cp == '\t' || cp == '\r' || cp == 0xA0) {
      space_ = !text.empty();
    } else if (cp >= ' ' && text.size() < kMaxTitle) {
      if (space_) text += ' ';
      space_ = false;
      appendUtf8(text, cp);
    }
  }
  std::string take() {
    space_ = false;
    std::string out;
    out.swap(text);
    return out;
  }
  std::string text;

 private:
  bool space_ = false;
};

class Book::Parser : public Markup::Handler {
 public:
  explicit Parser(Book &book) : book_(book) {}
  void onClose(const std::string &) override {}
  void onText(uint32_t) override {}
  Markup markup{*this};

 protected:
  Book &book_;
};

class Book::ContainerParser : public Parser {
 public:
  using Parser::Parser;
  void onOpen(const Tag &tag) override {
    if (tag.is("rootfile") && book_.packagePath_.empty())
      book_.packagePath_ = resolvePath("", tag.attribute("full-path"));
  }
};

// Font obfuscation does not prevent reading; any other encryption is DRM.
class Book::ProtectionParser : public Parser {
 public:
  using Parser::Parser;
  void onOpen(const Tag &tag) override {
    if (!tag.is("encryptionmethod")) return;
    const std::string algorithm = tag.attribute("algorithm");
    if (algorithm != "http://www.idpf.org/2008/embedding" && algorithm != "http://ns.adobe.com/pdf/enc#RC")
      book_.protected_ = true;
  }
};

class Book::PackageParser : public Parser {
 public:
  using Parser::Parser;
  void onOpen(const Tag &tag) override {
    field_ = nullptr;
    if (tag.is("title") && book_.title_.empty())
      field_ = &book_.title_;
    else if (tag.is("creator") && book_.author_.empty())
      field_ = &book_.author_;
    else if (tag.is("language") && book_.language_.empty())
      field_ = &book_.language_;
    else if (tag.is("item"))
      addItem(tag);
    else if (tag.is("spine"))
      ncxId_ = tag.attribute("toc");
    else if (tag.is("itemref") && refs_.size() < kNoChapter)
      refs_.push_back(hash(tag.attribute("idref"), false));
  }
  void onText(uint32_t cp) override {
    if (field_) line_.put(cp);
  }
  void onClose(const std::string &) override {
    if (field_) *field_ = line_.take();
    field_ = nullptr;
  }
  // Identifiers can only be resolved once the whole file has been read.
  void finish() {
    std::stable_sort(items_.begin(), items_.end(), [](const Ref &a, const Ref &b) { return a.id < b.id; });
    for (uint64_t id : refs_) {
      const auto it =
          std::lower_bound(items_.begin(), items_.end(), id, [](const Ref &r, uint64_t v) { return r.id < v; });
      if (it != items_.end() && it->id == id)
        book_.spine_.push_back({it->entry, 0, book_.zip_->entries()[it->entry].size, 0});
    }
  }

 private:
  struct Ref {
    uint64_t id;
    int entry;
  };

  void addItem(const Tag &tag) {
    const std::string type = tag.attribute("media-type"), id = tag.attribute("id");
    const std::string path = resolvePath(book_.packagePath_, tag.attribute("href"));
    if (type == "application/x-dtbncx+xml") {
      if (book_.ncxPath_.empty() || id == ncxId_) book_.ncxPath_ = path;
      return;
    }
    if (type.find("html") == std::string::npos && type != "text/x-oeb1-document" && type != "application/x-dtbook+xml")
      return;
    if (tag.attribute("properties").find("nav") != std::string::npos) book_.contentsPath_ = path;
    const int entry = book_.zip_->find(path);
    if (entry >= 0 && items_.size() < kNoChapter) items_.push_back({hash(id, false), entry});
  }

  std::string *field_ = nullptr;
  std::string ncxId_;
  Line line_;
  std::vector<Ref> items_;
  std::vector<uint64_t> refs_;
};

class Book::NavParser : public Parser {
 public:
  using Parser::Parser;
  void onOpen(const Tag &tag) override {
    if (tag.is("nav")) {
      const std::string type = tag.attribute("epub:type") + tag.attribute("role");
      inside_ = !seen_ && (type.empty() || type.find("toc") != std::string::npos);
      seen_ = seen_ || inside_;
    } else if (tag.is("ol")) {
      level_++;
    } else if (inside_ && tag.is("a")) {
      href_ = tag.attribute("href");
      line_.take();
    }
  }
  void onText(uint32_t cp) override {
    if (!href_.empty()) line_.put(cp);
  }
  void onClose(const std::string &name) override {
    if (name == "nav")
      inside_ = false;
    else if (name == "ol")
      level_--;
    else if (name == "a" && !href_.empty()) {
      book_.addToc(href_, line_.take(), level_ - 1);
      href_.clear();
    }
  }

 private:
  std::string href_;
  Line line_;
  int level_ = 0;
  bool inside_ = false, seen_ = false;
};

class Book::NcxParser : public Parser {
 public:
  using Parser::Parser;
  void onOpen(const Tag &tag) override {
    if (tag.is("navpoint"))
      level_++;
    else if (tag.is("navlabel"))
      label_ = level_ > 0, line_.take();
    else if (tag.is("content") && level_ > 0)
      book_.addToc(tag.attribute("src"), line_.take(), level_ - 1);
  }
  void onText(uint32_t cp) override {
    if (label_) line_.put(cp);
  }
  void onClose(const std::string &name) override {
    if (name == "navpoint")
      level_--;
    else if (name == "navlabel")
      label_ = false;
  }

 private:
  Line line_;
  int level_ = 0;
  bool label_ = false;
};

// -----------------------------------------------------------------------------

Book::Book(const std::string &path) : file_(storage::open(path)) {
  const size_t dot = path.rfind('.'), slash = path.rfind('/') + 1;
  fileName_ = title_ = path.substr(slash, dot > slash ? dot - slash : std::string::npos);
  isText_ = dot != std::string::npos && lower(path[dot + 1]) == 't';
  if (!file_ || file_->size() == 0) {
    fail(file_ ? "This file is empty." : "Cannot open this file. Is the SD card inserted?");
    return;
  }
  fileSize_ = file_->size();
  if (!isText_) zip_.reset(new Zip(file_));
}

Book::~Book() = default;

bool Book::fail(const char *message) {
  error_ = message;
  return false;
}

bool Book::step() {
  if (error_) return false;
  return isText_ ? stepText() : stepEpub();
}

// A TXT is split into parts of fixed size: reading can resume in the middle without rereading everything.
bool Book::stepText() {
  if (spine_.empty()) {
    std::string sample(4 * kBlock, '\0');
    sample.resize(file_->read(&sample[0], sample.size()));
    if (sample.compare(0, 2, "\xFF\xFE") == 0 || sample.compare(0, 2, "\xFE\xFF") == 0)
      return fail("This text is encoded in UTF-16. Save it as UTF-8 to read it here.");
    examine(sample);
  }

  // A part starts after a line break, failing that after a space or on a whole character.
  const uint32_t begin = spine_.empty() ? 0 : spine_.back().begin + spine_.back().size;
  uint32_t end = fileSize_ - begin > kTextPart + kTextPart / 2 ? begin + kTextPart : fileSize_;
  if (end < fileSize_ && file_->seek(end)) {
    char block[512];
    const size_t n = file_->read(block, sizeof block);
    const void *cut = memchr(block, '\n', n);
    if (!cut) cut = memchr(block, ' ', n);
    size_t skip = cut ? static_cast<const char *>(cut) - block + 1 : 0;
    while (!cut && skip < n && skip < 3 && (static_cast<uint8_t>(block[skip]) & 0xC0) == 0x80) skip++;
    end += skip;
  }
  spine_.push_back({-1, begin, end - begin, 0});
  if (end < fileSize_ && spine_.size() < kMaxToc) return true;

  finishSpine();
  for (size_t i = 0; i < spine_.size() && spine_.size() > 1; i++) {
    toc_.push_back({static_cast<uint16_t>(i), 0, static_cast<uint32_t>(titles_.size()), 0});
    titles_ += std::to_string(percent(i, 0)) + "% of the text";
    titles_ += '\0';
  }
  return false;
}

// Lines cut at a fixed width (Project Gutenberg)? French text?
void Book::examine(const std::string &sample) {
  size_t lines = 0, full = 0, accents = 0, longest = 0;
  for (size_t at = 0; at < sample.size();) {
    size_t end = sample.find('\n', at);
    if (end == std::string::npos) end = sample.size();
    lines += end - at > 1;
    full += end - at >= 45;
    longest = std::max(longest, end - at);
    at = end + 1;
  }
  for (char c : sample) accents += static_cast<uint8_t>(c) >= 0xC0;
  wrapped_ = longest <= 100 && full * 2 > lines;
  french_ = accents * 100 > sample.size();
}

bool Book::open(const std::string &path, Parser *parser) {
  parser_.reset(parser);
  parsed_ = 0;
  source_ = zip_->open(zip_->find(path));
  return source_ != nullptr;
}

bool Book::stepEpub() {
  if (stage_ == Directory) {
    if (zip_->step()) return true;
    if (!zip_->ok()) return fail(kNotEpub);
    if (zip_->find("META-INF/rights.xml") >= 0 || zip_->find("META-INF/license.lcpl") >= 0) return fail(kProtected);
    stage_ = Container;
    return open("META-INF/container.xml", new ContainerParser(*this)) || fail(kNotEpub);
  }

  char block[kBlock];
  const size_t n = parsed_ < kMaxMetadata ? source_->read(block, sizeof block) : 0;
  if (n > 0) {
    parsed_ += n;
    parser_->markup.feed(block, n);
    return true;
  }
  parser_->markup.finish();

  switch (stage_) {
    case Container:
      if (packagePath_.empty()) return fail(kNotEpub);
      stage_ = Protection;
      if (open("META-INF/encryption.xml", new ProtectionParser(*this))) return true;
      [[fallthrough]];  // no encryption file
    case Protection:
      if (protected_) return fail(kProtected);
      stage_ = Package;
      title_.clear();
      return open(packagePath_, new PackageParser(*this)) || fail(kNotEpub);
    case Package: {
      static_cast<PackageParser &>(*parser_).finish();
      if (spine_.empty()) return fail(kNotEpub);
      finishSpine();
      french_ = language_.empty() || (lower(language_[0]) == 'f' && language_.size() > 1 && lower(language_[1]) == 'r');
      stage_ = Contents;
      if (!contentsPath_.empty() && open(contentsPath_, new NavParser(*this))) return true;
      contentsPath_ = ncxPath_;
      if (!ncxPath_.empty() && open(ncxPath_, new NcxParser(*this))) return true;
      break;
    }
    default:
      // An empty or unreadable EPUB 3 table gives the older one its chance.
      if (toc_.empty() && contentsPath_ != ncxPath_) {
        contentsPath_ = ncxPath_;
        if (open(ncxPath_, new NcxParser(*this))) return true;
      }
  }
  finishToc();
  return false;
}

void Book::finishSpine() {
  if (zip_) chapterOfEntry_.assign(zip_->entries().size(), kNoChapter);
  for (size_t i = 0; i < spine_.size(); i++) {
    spine_[i].before = total_;
    total_ += spine_[i].size;
    if (spine_[i].entry >= 0 && chapterOfEntry_[spine_[i].entry] == kNoChapter) chapterOfEntry_[spine_[i].entry] = i;
  }
}

void Book::addToc(const std::string &href, const std::string &title, int level) {
  if (toc_.size() >= kMaxToc || title.empty()) return;
  std::string anchor;
  const int entry = zip_->find(resolvePath(contentsPath_, href, &anchor));
  if (entry < 0 || chapterOfEntry_[entry] == kNoChapter) return;
  toc_.push_back({chapterOfEntry_[entry], static_cast<uint8_t>(std::max(0, std::min(level, 3))),
                  static_cast<uint32_t>(titles_.size()), anchor.empty() ? 0 : hash(anchor, false)});
  titles_ += title;
  titles_ += '\0';
}

void Book::finishToc() {
  source_.reset();
  parser_.reset();
  if (title_.empty()) title_ = fileName_;
}

std::unique_ptr<Chapter> Book::openChapter(size_t index) const {
  const Item &item = spine_[index];
  if (isText_) {
    std::unique_ptr<Source> source(new FileRange(file_, item.begin, item.begin + item.size));
    return std::unique_ptr<Chapter>(
        new Chapter(std::move(source), item.size, wrapped_ ? Chapter::WrappedText : Chapter::Text, {}));
  }
  std::vector<Chapter::Anchor> anchors;
  for (size_t i = 0; i < toc_.size(); i++)
    if (toc_[i].chapter == index && toc_[i].anchor) anchors.push_back({toc_[i].anchor, static_cast<uint32_t>(i)});
  return std::unique_ptr<Chapter>(new Chapter(zip_->open(item.entry), item.size, Chapter::Xhtml, std::move(anchors)));
}

int Book::percent(size_t chapter, float fraction) const {
  if (total_ == 0 || chapter >= spine_.size()) return 0;
  return static_cast<int>((spine_[chapter].before + static_cast<double>(fraction) * spine_[chapter].size) * 100 /
                          total_);
}

}  // namespace reader
