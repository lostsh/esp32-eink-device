// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "markdown.h"

#include <ctype.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "articles.h"
#include "text.h"

namespace feeds {
namespace {

bool isAlnum(char c) { return isalnum(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80; }
bool isBlank(char c) { return c == ' ' || c == '\n' || c == 0; }

std::string inlineHtml(const std::string &s) {
  std::string out;
  bool on[2] = {};  // italic, bold
  const auto at = [&](size_t i) { return i < s.size() ? s[i] : '\0'; };
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i], next = at(i + 1), before = i ? s[i - 1] : '\0';
    if (c == '\\' && ispunct(static_cast<unsigned char>(next))) {
      out += escapeHtml(std::string(1, next));
      i++;
    } else if (c == '`') {
      const size_t start = std::min(s.find_first_not_of('`', i), s.size());
      const std::string ticks = s.substr(i, start - i);
      const size_t end = s.find(ticks, start);
      out += end == std::string::npos ? ticks : "<code>" + escapeHtml(s.substr(start, end - start)) + "</code>";
      i = (end == std::string::npos ? start : end + ticks.size()) - 1;
    } else if (c == '*' || c == '_') {
      const bool bold = next == c;
      const std::string mark(bold ? 2 : 1, c);
      const char after = at(i + mark.size());
      const bool insideWord = c == '_' && isAlnum(before) && isAlnum(after);
      const bool closes = on[bold] && !isBlank(before);
      const bool opens = !on[bold] && !isBlank(after) && s.find(mark, i + mark.size()) != std::string::npos;
      if (!insideWord && (closes || opens)) {
        out += closes ? (bold ? "</b>" : "</i>") : (bold ? "<b>" : "<i>");
        on[bold] = !closes;
      } else {
        out += mark;
      }
      i += bold;
    } else if (c == '[' || (c == '!' && next == '[')) {
      const size_t start = i + 1 + (c == '!');
      size_t end = start;
      while (end < s.size() && end - start < 300 && s[end] != ']') end++;
      // Both searches are short: a flood of "[" must not cost a pass over the whole text each.
      size_t close = s.size();
      if (at(end) == ']' && at(end + 1) == '(')
        for (close = end; close < s.size() && close - end < 2000 && s[close] != ')';) close++;
      if (at(close) != ')') {
        out += c;
        continue;
      }
      out += escapeHtml(s.substr(start, end - start));
      i = close;
    } else if (c == '<' && !isalpha(static_cast<unsigned char>(next)) && next != '/') {
      out += "&lt;";
    } else {
      out += c;
    }
  }
  if (on[0]) out += "</i>";
  if (on[1]) out += "</b>";
  return out;
}

class Converter {
 public:
  void line(const std::string &raw) {
    size_t indent = 0;
    while (indent < raw.size() && (raw[indent] == ' ' || raw[indent] == '\t')) indent++;
    const std::string s = raw.substr(indent);
    const bool fence = s.compare(0, 3, "```") == 0 && s.find("```", 3) == std::string::npos;
    if (code_) {
      if (fence)
        out_ += "</pre>";
      else
        out_ += escapeHtml(raw) + "\n";
      code_ = !fence;
      return;
    }
    if (fence) {
      flush();
      out_ += "<pre>";
      code_ = true;
      return;
    }
    if (s.empty()) {
      flush();
      blank_ = true;
      return;
    }
    const bool afterBlank = blank_;
    blank_ = false;

    const size_t hashes = std::min(s.find_first_not_of('#'), s.size());
    if (hashes >= 1 && hashes <= 6 && hashes < s.size() && s[hashes] == ' ') {
      closeLists();
      const std::string name = "h" + std::to_string(hashes);
      out_ += "<" + name + ">" + inlineHtml(s.substr(hashes + 1)) + "</" + name + ">";
      return;
    }
    if (s.size() >= 3 && s.find_first_not_of(s[0]) == std::string::npos && strchr("-*_", s[0])) {
      closeLists();
      out_ += "<hr>";
      return;
    }
    if (s[0] == '>') {
      flush();
      open_ = "<blockquote>";
      close_ = "</blockquote>";
      text_ = s.substr(1);
      return flush();
    }
    if (s[0] == '|') {  // table: one line per row
      flush();
      if (s.find_first_not_of("|-: ") == std::string::npos) return;
      const size_t end = s.find_last_not_of("| ");
      for (size_t i = 1; i <= end && end != std::string::npos; i++) text_ += s[i] == '|' ? "\u00B7" : s.substr(i, 1);
      return flush();
    }
    size_t digits = 0;
    while (digits < s.size() && digits < 4 && isdigit(static_cast<unsigned char>(s[digits]))) digits++;
    const bool numbered = digits > 0 && s.size() > digits + 1 && (s[digits] == '.' || s[digits] == ')');
    const size_t marker = numbered ? digits : 0;
    if ((numbered || strchr("-*+", s[0])) && s.size() > marker + 1 && s[marker + 1] == ' ') {
      flush();
      while (!lists_.empty() && indent < lists_.back().indent) closeList();
      if (lists_.empty() || indent > lists_.back().indent + 1) {
        if (lists_.size() < 8) {
          lists_.push_back({indent, numbered});
          out_ += numbered ? "<ol>" : "<ul>";
        }
      }
      open_ = "<li>";
      close_ = "</li>";
      text_ = s.substr(marker + 2);
      return;
    }
    if (afterBlank && indent == 0) closeLists();
    text_ += (text_.empty() ? "" : "\n") + s;
  }

  std::string finish() {
    if (code_) out_ += "</pre>";
    closeLists();
    return std::move(out_);
  }

 private:
  struct List {
    size_t indent;
    bool numbered;
  };

  void flush() {
    if (!text_.empty()) out_ += open_ + inlineHtml(text_) + close_;
    text_.clear();
    open_ = "<p>";
    close_ = "</p>";
  }
  void closeList() {
    out_ += lists_.back().numbered ? "</ol>" : "</ul>";
    lists_.pop_back();
  }
  void closeLists() {
    flush();
    while (!lists_.empty()) closeList();
  }

  std::string out_, text_, open_ = "<p>", close_ = "</p>";
  std::vector<List> lists_;
  bool code_ = false, blank_ = false;
};

}  // namespace

std::string markdownToHtml(const std::string &markdown) {
  Converter converter;
  const size_t size = std::min(markdown.size(), kMaxArticle);
  for (size_t at = 0; at < size;) {
    const size_t end = std::min(markdown.find('\n', at), size);
    std::string line = markdown.substr(at, end - at);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    converter.line(line);
    at = end + 1;
  }
  return converter.finish();
}

}  // namespace feeds
