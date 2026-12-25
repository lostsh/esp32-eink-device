// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Tolerant XML/HTML reader, streaming and with bounded memory. It builds no tree and does not
// check nesting: a malformed book can still be read.
#include "text.h"

namespace reader {

class Tag {
 public:
  Tag(const std::string &name, const std::string &raw) : name(name), raw_(raw) {}
  bool is(const char *other) const { return name == other; }
  // Value with entities decoded, empty if the attribute is missing.
  std::string attribute(const char *key) const;

  const std::string &name;  // in lowercase, without namespace prefix

 private:
  const std::string &raw_;
};

class Markup {
 public:
  class Handler {
   public:
    virtual ~Handler() = default;
    virtual void onOpen(const Tag &tag) = 0;
    virtual void onClose(const std::string &name) = 0;
    virtual void onText(uint32_t cp) = 0;
  };

  explicit Markup(Handler &handler) : handler_(handler) {}
  void feed(const char *data, size_t size);
  void finish();

 private:
  enum State : uint8_t { Text, Entity, TagStart, InTag, Bang, Comment, Cdata, Declaration, Instruction, Raw };
  void step(char c);
  void text(char c);
  void emit(uint32_t cp);
  void flushEntity(bool complete);
  void endTag();

  Handler &handler_;
  Decoder decoder_;
  State state_ = Text;
  std::string token_;    // current tag, entity or start of declaration
  std::string rawName_;  // element whose contents are ignored: script or style
  char quote_ = 0, last_ = 0;
  bool overflow_ = false;
  int depth_ = 0;  // brackets of a DOCTYPE, or closing characters already matched
};

}  // namespace reader
