// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Text building blocks shared by the engine: UTF-8, entities, internal paths of an EPUB.
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace reader {

char lower(char c);
// FNV-1a. `fold` ignores ASCII case: EPUBs often get the case wrong in their paths.
uint64_t hash(const std::string &s, bool fold);

void appendUtf8(std::string &out, uint32_t cp);
// Advances `p` by one character; the text must be UTF-8 produced by appendUtf8().
uint32_t nextUtf8(const char *&p, const char *end);

uint32_t fromWindows1252(uint8_t byte);
// Name without "&" or ";". 0 if unknown.
uint32_t entity(const std::string &name);
// "e" + combining accent (texts from macOS); 0 if the pair does not exist.
uint32_t compose(uint32_t base, uint32_t mark);

// Resolves `href` from the folder of the file `base`; the anchor, if any, goes to `fragment`.
std::string resolvePath(const std::string &base, const std::string &href, std::string *fragment = nullptr);

// Bytes to characters. Anything that is not valid UTF-8 is read as Windows-1252,
// which covers old files without having to guess their encoding.
class Decoder {
 public:
  template <typename F>
  void feed(uint8_t b, F &&out) {
    if (need_) {
      if ((b & 0xC0) == 0x80) {
        pending_[count_++] = b;
        if (count_ < need_) return;
        const uint32_t cp = value();
        if (!cp) return flush(out);
        need_ = 0;
        return out(cp);
      }
      flush(out);
    }
    if (b < 0x80) return out(b);
    if (b < 0xC2 || b > 0xF4) return out(fromWindows1252(b));
    pending_[0] = b;
    count_ = 1;
    need_ = b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
  }
  template <typename F>
  void flush(F &&out) {
    const int n = need_ ? count_ : 0;
    need_ = 0;
    for (int i = 0; i < n; i++) out(fromWindows1252(pending_[i]));
  }

 private:
  uint32_t value() const;  // 0 if the sequence is invalid
  uint8_t pending_[4];
  int count_ = 0, need_ = 0;
};

}  // namespace reader
