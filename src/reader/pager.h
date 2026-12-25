// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Navigation in an open book. All the work is split into short steps: the requested page
// first, then the next and the previous ones, ready before the reader turns the page.
#include "book.h"
#include "layout.h"

namespace reader {

class Pager {
 public:
  Pager(const Book &book, const Metrics &metrics);

  void goTo(size_t chapter, uint32_t position);
  void goToEntry(size_t tocIndex);
  // Call after a change of measurements: keeps the place in the text.
  void relayout();
  // Turns right away if the page is ready, otherwise as soon as it is.
  void turn(int direction);

  // Advances the work by one step. False when there is nothing left to prepare.
  bool step();
  // Page to show; nullptr until the first one is ready.
  const Page *page() const { return current_.state == Slot::Ready ? &current_.page : nullptr; }
  uint32_t revision() const { return revision_; }  // changes with the page
  bool waiting() const { return wanted_ != 0 || current_.state == Slot::Pending; }
  bool atEnd() const { return current_.state == Slot::Ready && next_.state == Slot::None; }
  bool failed() const { return failed_; }

 private:
  struct Slot {
    enum State { Pending, Ready, None } state = None;  // None: there is no such page
    enum Mode { From, Before, End, Entry } mode = From;
    size_t chapter = 0;
    uint32_t at = 0;    // position (From, Before) or table entry (Entry)
    int direction = 1;  // where to go on if the chapter is empty
    Page page;
  };

  static Slot request(Slot::Mode mode, size_t chapter, uint32_t at, int direction);
  Slot after(const Page &page) const;
  Slot before(const Page &page) const;
  void prepareNeighbours();
  void applyTurn();
  bool resolve(Slot &slot);  // true if work remains
  Chapter &chapter(size_t index);
  void describe(const Chapter &chapter, Page &page) const;

  const Book &book_;
  Layout layout_;
  Slot current_, next_, previous_;
  struct Cached {
    size_t index = 0;
    std::unique_ptr<Chapter> chapter;
  } cache_[2];
  int wanted_ = 0;
  uint32_t revision_ = 0;
  bool failed_ = false;
};

}  // namespace reader
