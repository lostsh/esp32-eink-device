// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdio.h>
#include <stdlib.h>

#include <string>

#include "feeds/byte_source.h"

// Responses in the format of the services on December 25, 2026. The articles of LinuxFr and Lobsters are invented.
inline std::string fixture(const char *name) {
  const std::string path = std::string("sim/fixtures/") + name;
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) {
    perror(path.c_str());
    exit(1);
  }
  std::string out;
  for (int c; (c = fgetc(f)) != EOF;) out += static_cast<char>(c);
  fclose(f);
  return out;
}

class TextSource : public feeds::ByteSource {
 public:
  explicit TextSource(std::string s) : s_(std::move(s)) {}
  int read() override { return pos_ < s_.size() ? static_cast<unsigned char>(s_[pos_++]) : -1; }
  size_t consumed() const { return pos_; }

 private:
  std::string s_;
  size_t pos_ = 0;
};
