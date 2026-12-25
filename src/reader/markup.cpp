// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "markup.h"

#include <ctype.h>
#include <string.h>

namespace reader {

static constexpr size_t kMaxTag = 2048;
static constexpr size_t kMaxEntity = 10;

static bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static bool isLetter(char c) { return lower(c) >= 'a' && lower(c) <= 'z'; }

static std::string decodeEntities(const std::string &in) {
  std::string out;
  for (size_t i = 0; i < in.size(); i++) {
    const size_t end = in[i] == '&' ? in.find(';', i) : std::string::npos;
    const uint32_t cp = end != std::string::npos && end - i <= kMaxEntity ? entity(in.substr(i + 1, end - i - 1)) : 0;
    if (cp) {
      appendUtf8(out, cp);
      i = end;
    } else {
      out += in[i];
    }
  }
  return out;
}

std::string Tag::attribute(const char *key) const {
  const std::string &s = raw_;
  size_t i = 0;
  while (i < s.size() && !isSpace(s[i])) i++;  // element name
  while (i < s.size()) {
    while (i < s.size() && (isSpace(s[i]) || s[i] == '/')) i++;
    const size_t name = i;
    while (i < s.size() && s[i] != '=' && !isSpace(s[i])) i++;
    const size_t nameEnd = i;
    while (i < s.size() && isSpace(s[i])) i++;
    if (i >= s.size()) break;
    if (s[i] != '=') continue;
    i++;
    while (i < s.size() && isSpace(s[i])) i++;
    size_t begin = i, end;
    if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
      begin = i + 1;
      end = s.find(s[i], begin);
      if (end == std::string::npos) end = s.size();
      i = end + 1;
    } else {
      while (i < s.size() && !isSpace(s[i])) i++;
      end = i;
    }
    size_t k = 0;
    while (key[k] && name + k < nameEnd && lower(s[name + k]) == key[k]) k++;
    if (!key[k] && name + k == nameEnd) return decodeEntities(s.substr(begin, end - begin));
  }
  return "";
}

void Markup::feed(const char *data, size_t size) {
  for (size_t i = 0; i < size; i++) step(data[i]);
}

void Markup::finish() {
  if (state_ == Entity) flushEntity(false);
  decoder_.flush([this](uint32_t cp) { handler_.onText(cp); });
  state_ = Text;
}

void Markup::text(char c) {
  decoder_.feed(static_cast<uint8_t>(c), [this](uint32_t cp) { handler_.onText(cp); });
}

void Markup::emit(uint32_t cp) {
  decoder_.flush([this](uint32_t v) { handler_.onText(v); });
  handler_.onText(cp);
}

void Markup::flushEntity(bool complete) {
  state_ = Text;
  if (const uint32_t cp = complete ? entity(token_) : 0) return emit(cp);
  emit('&');
  for (char c : token_) text(c);
  if (complete) text(';');
}

void Markup::step(char c) {
  switch (state_) {
    case Text:
      if (c == '<')
        state_ = TagStart;
      else if (c == '&')
        state_ = Entity, token_.clear();
      else
        text(c);
      break;
    case Entity:
      if (c == ';') return flushEntity(true);
      if (token_.size() < kMaxEntity && (isalnum(static_cast<unsigned char>(c)) || (c == '#' && token_.empty()))) {
        token_ += c;
        return;
      }
      flushEntity(false);
      step(c);
      break;
    case TagStart:
      token_.clear();
      quote_ = last_ = 0;
      overflow_ = false;
      if (isLetter(c) || c == '/') {
        token_ += c;
        state_ = InTag;
      } else if (c == '!') {
        state_ = Bang;
      } else if (c == '?') {
        state_ = Instruction;
      } else {
        state_ = Text;
        emit('<');
        step(c);
      }
      break;
    case InTag:
      if (quote_) {
        if (c == quote_) quote_ = 0;
      } else if (c == '>') {
        return endTag();
      } else if (c == '<') {
        state_ = TagStart;
        return;
      } else if ((c == '"' || c == '\'') && last_ == '=') {
        quote_ = c;
      }
      if (!isSpace(c)) last_ = c;
      if (token_.size() < kMaxTag) {
        token_ += c;
      } else {
        overflow_ = true;
        quote_ = 0;  // quote never closed: the tag ends at the next ">"
      }
      break;
    case Bang:
      token_ += c;
      depth_ = 0;
      if (token_ == "--")
        state_ = Comment;
      else if (token_ == "[CDATA[")
        state_ = Cdata;
      else if (strncmp(token_.c_str(), "--", token_.size()) != 0 &&
               strncmp(token_.c_str(), "[CDATA[", token_.size()) != 0) {
        if (c == '>')
          state_ = Text;
        else
          state_ = Declaration, depth_ = c == '[';
      }
      break;
    case Comment:
      if (c == '-')
        depth_ = depth_ < 2 ? depth_ + 1 : 2;
      else if (c == '>' && depth_ == 2)
        state_ = Text;
      else
        depth_ = 0;
      break;
    case Cdata:
      if (c == ']') {
        if (depth_ == 2)
          text(']');
        else
          depth_++;
      } else if (c == '>' && depth_ == 2) {
        state_ = Text;
      } else {
        for (; depth_ > 0; depth_--) text(']');
        text(c);
      }
      break;
    case Declaration:
      if (c == '[')
        depth_++;
      else if (c == ']')
        depth_ -= depth_ > 0;
      else if (c == '>' && depth_ == 0)
        state_ = Text;
      break;
    case Instruction:
      if (c == '>') state_ = Text;
      break;
    case Raw: {
      // depth_: length already matched of "</name".
      const size_t at = depth_;
      const char expected = at == 0 ? '<' : at == 1 ? '/' : rawName_[at - 2];
      if (lower(c) == expected) {
        if (++depth_ == static_cast<int>(rawName_.size()) + 2) {
          token_ = "/" + rawName_;
          quote_ = last_ = 0;
          overflow_ = false;
          state_ = InTag;
        }
      } else {
        depth_ = c == '<';
      }
      break;
    }
  }
}

void Markup::endTag() {
  state_ = Text;
  decoder_.flush([this](uint32_t cp) { handler_.onText(cp); });
  const bool closing = token_[0] == '/';
  size_t begin = closing, end = begin;
  while (end < token_.size() && !isSpace(token_[end]) && token_[end] != '/') {
    if (token_[end] == ':') begin = end + 1;
    end++;
  }
  std::string name = token_.substr(begin, end - begin);
  for (char &c : name) c = lower(c);
  if (closing) return handler_.onClose(name);

  const bool empty = !overflow_ && token_.back() == '/';
  handler_.onOpen(Tag(name, token_));
  if (empty) {
    handler_.onClose(name);
  } else if (name == "script" || name == "style") {
    rawName_ = name;
    depth_ = 0;
    state_ = Raw;
  }
}

}  // namespace reader
