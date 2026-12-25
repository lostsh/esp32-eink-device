// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "pager.h"

namespace reader {

Pager::Pager(const Book &book, const Metrics &metrics) : book_(book), layout_(metrics) {
  layout_.setFrench(book.french());
}

Pager::Slot Pager::request(Slot::Mode mode, size_t chapter, uint32_t at, int direction) {
  Slot s;
  s.state = Slot::Pending;
  s.mode = mode;
  s.chapter = chapter;
  s.at = at;
  s.direction = direction;
  return s;
}

void Pager::goTo(size_t chapter, uint32_t position) {
  if (chapter >= book_.chapterCount()) chapter = position = 0;
  current_ = request(Slot::From, chapter, position, 1);
  next_ = previous_ = Slot();
  wanted_ = 0;
}

void Pager::goToEntry(size_t index) {
  const TocEntry &e = book_.toc()[index];
  goTo(e.chapter, 0);
  if (e.anchor) current_.mode = Slot::Entry, current_.at = index;
}

void Pager::relayout() {
  if (current_.state == Slot::Ready) goTo(current_.page.chapter, current_.page.start);
}

void Pager::turn(int direction) {
  wanted_ = direction;
  applyTurn();
}

Pager::Slot Pager::after(const Page &p) const {
  if (!p.last) return request(Slot::From, p.chapter, p.end, 1);
  return p.chapter + 1u < book_.chapterCount() ? request(Slot::From, p.chapter + 1, 0, 1) : Slot();
}

Pager::Slot Pager::before(const Page &p) const {
  if (p.start > 0) return request(Slot::Before, p.chapter, p.start, -1);
  return p.chapter > 0 ? request(Slot::End, p.chapter - 1, 0, -1) : Slot();
}

void Pager::applyTurn() {
  if (wanted_ == 0 || current_.state != Slot::Ready) return;
  Slot &target = wanted_ > 0 ? next_ : previous_;
  if (target.state == Slot::Pending) return;
  const bool forward = wanted_ > 0;
  wanted_ = 0;
  if (target.state == Slot::None) return;  // start or end of the book
  Slot old = std::move(current_);
  current_ = std::move(target);
  if (forward) {
    previous_ = std::move(old);
    next_ = after(current_.page);
  } else {
    // The page being left only follows this one if they touch.
    const Page &p = current_.page, &q = old.page;
    const bool adjacent = p.chapter == q.chapter ? p.end == q.start : p.last && q.start == 0;
    next_ = adjacent ? std::move(old) : after(p);
    previous_ = before(p);
  }
  revision_++;
}

bool Pager::step() {
  if (failed_) return false;
  if (current_.state == Slot::Pending) {
    if (!resolve(current_) && current_.state == Slot::Ready) {
      next_ = after(current_.page);
      previous_ = before(current_.page);
      revision_++;
    }
    return true;
  }
  Slot &first = wanted_ < 0 ? previous_ : next_, &second = wanted_ < 0 ? next_ : previous_;
  if (first.state == Slot::Pending)
    resolve(first);
  else if (second.state == Slot::Pending)
    resolve(second);
  applyTurn();
  return next_.state == Slot::Pending || previous_.state == Slot::Pending;
}

// Two chapters in memory at most: the one of the page shown and a neighbor.
Chapter &Pager::chapter(size_t index) {
  for (Cached &c : cache_)
    if (c.chapter && c.index == index) return *c.chapter;
  Cached &slot = cache_[cache_[0].chapter && cache_[0].index == current_.chapter ? 1 : 0];
  slot.chapter.reset();
  slot.chapter = book_.openChapter(index);
  slot.index = index;
  return *slot.chapter;
}

bool Pager::resolve(Slot &slot) {
  Chapter *source = &chapter(slot.chapter);
  const uint32_t begin = source->text().begin();
  // The start of the useful text was recycled: only a new pass from the beginning will bring it back.
  if (begin > 0 && slot.mode != Slot::End && slot.mode != Slot::Entry && slot.at < begin + Layout::kReach) {
    for (Cached &c : cache_)
      if (c.chapter.get() == source) c.chapter.reset();
    source = &chapter(slot.chapter);
  }

  bool ready = source->done();
  if (slot.mode == Slot::Entry) {
    for (const Chapter::Mark &m : source->marks()) {
      if (m.index != slot.at) continue;
      slot.mode = Slot::From;
      slot.at = m.at;
      break;
    }
    if (slot.mode == Slot::Entry && ready) slot.mode = Slot::From, slot.at = 0;  // missing anchor
  }
  if (slot.mode == Slot::From) ready = ready || source->text().end() >= slot.at + Layout::kReach;
  if (slot.mode == Slot::Before) ready = ready || source->text().end() >= slot.at;
  if (!ready) {
    source->pump();
    failed_ = source->failed();
    return true;
  }

  const TextStore &text = source->text();
  if (text.end() == 0) {  // empty chapter (cover image): move on to its neighbor
    const size_t last = book_.chapterCount() - 1;
    const bool edge = slot.direction > 0 ? slot.chapter == last : slot.chapter == 0;
    if (!edge) {
      slot.chapter += slot.direction;
      slot.mode = slot.direction > 0 ? Slot::From : Slot::End;
      slot.at = 0;
      return true;
    }
    if (&slot != &current_) {
      slot.state = Slot::None;
      return false;
    }
  }
  uint32_t start = std::min(slot.at, text.end() ? text.end() - 1 : 0);
  if (slot.mode == Slot::Before) start = layout_.startBefore(text, slot.at);
  if (slot.mode == Slot::End) start = layout_.startBefore(text, text.end());
  layout_.build(text, start, slot.page);
  slot.page.chapter = slot.chapter;
  describe(*source, slot.page);
  slot.state = Slot::Ready;
  return false;
}

void Pager::describe(const Chapter &chapter, Page &page) const {
  page.last = chapter.done() && page.end >= chapter.text().end();
  page.percent = book_.percent(page.chapter, chapter.fraction(page.end));
  page.toc = -1;
  const std::vector<TocEntry> &toc = book_.toc();
  uint32_t best = 0;
  // Keeps the entry furthest into the book that starts before the end of the page.
  const auto consider = [&](uint32_t index, uint32_t at) {
    if (page.toc >= 0) {
      const uint16_t kept = toc[page.toc].chapter;
      if (toc[index].chapter < kept || (toc[index].chapter == kept && at < best)) return;
    }
    page.toc = index;
    best = at;
  };
  for (size_t i = 0; i < toc.size(); i++)
    if (toc[i].chapter < page.chapter || (toc[i].chapter == page.chapter && !toc[i].anchor)) consider(i, 0);
  for (const Chapter::Mark &m : chapter.marks())
    if (m.at < page.end) consider(m.index, m.at);
}

}  // namespace reader
