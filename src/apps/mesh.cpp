// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mesh/service.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <memory>
#include <string>

#include "apps.h"
#include "core/app_manager.h"
#include "gps/service.h"
#include "gps/geo.h"
#include "hal/hal.h"
#include "mesh/radio_plan.h"
#include "page.h"
#include "ui/keyboard.h"
#include "ui/scroll.h"
#include "ui/ui.h"

namespace apps {
namespace {

using messaging::Consent;
using messaging::Conversation;
using messaging::Kind;
using messaging::Message;
using messaging::Peer;
using messaging::Result;
using messaging::State;
using messaging::Test;

constexpr int kMargin = 20, kInner = 540 - 2 * kMargin;
constexpr int kFootHeight = 92;
constexpr int kRowHeight = 107, kGroupHeight = 44;
constexpr int kNoticeHeight = 40;
constexpr int kScrollX = 540 - ui::kScrollWidth - 8;
constexpr int kNewHeight = 38;  // "New messages"
// A chatty channel must not keep the screen flashing.
constexpr uint32_t kRefreshMs = 1500;

const char *plural(int n) { return n == 1 ? "" : "s"; }

bool isToday(uint32_t at) {
  const time_t then = at, current = time(nullptr);
  tm t, today;
  localtime_r(&then, &t);
  localtime_r(&current, &today);
  return t.tm_yday == today.tm_yday && t.tm_year == today.tm_year;
}

std::string date(uint32_t at, const char *pattern) {
  const time_t then = at;
  tm t;
  localtime_r(&then, &t);
  char text[32];
  strftime(text, sizeof text, pattern, &t);
  return text;
}

// "14:05" today, "24 Dec" before; empty if the time was unknown.
std::string when(uint32_t at) { return at ? date(at, isToday(at) ? "%H:%M" : "%d %b") : ""; }

std::string whenExactly(uint32_t at) {
  return at ? date(at, isToday(at) ? "today at %H:%M" : "%d %b at %H:%M") : "time unknown";
}

// Below -10 dB nothing is understood with these radio settings.
const char *quality(float snr) { return snr >= 0 ? "good" : snr >= -6 ? "fair" : "weak"; }

const char *kindName(Kind kind) {
  switch (kind) {
    case Kind::Person:
      return "Person";
    case Kind::Repeater:
      return "Repeater";
    case Kind::Room:
      return "Room server";
    case Kind::Sensor:
      return "Sensor";
    case Kind::Unknown:
      break;
  }
  return "Device";
}

std::string nameOf(const Peer &p) { return *p.name ? p.name : format("%s %.8s", kindName(p.kind), p.key); }

std::string wayOf(const Peer &p) {
  return p.hops < 0 ? "" : !p.hops ? "direct" : format("through %d repeater%s", p.hops, plural(p.hops));
}

// Where it is, seen from here: "3.2 km north-east of you".
std::string direction(const Peer &p, const gps::Fix &here) {
  float east, north;
  geo::offset(here.latitude, here.longitude, p.latitude, p.longitude, east, north);
  const float metres = hypotf(east, north);
  if (metres < 50) return "where you are";
  return roughly(metres).text() + " " + cardinal(atan2f(east, north) * 180 / M_PI) + " of you";
}

// Items of various heights in a window that only shows whole ones.
struct Pager {
  std::vector<int> heights;
  int room = 0;
  int first = 0, end = 0;  // shown

  int size() const { return heights.size(); }
  int sum(int from, int to) const {
    int total = 0;
    for (int i = from; i < to; i++) total += heights[i];
    return total;
  }
  // First item of the page that finishes with `last`.
  int pageEnding(int last) const {
    int i = std::max(last, 0);
    for (int left = room - (last >= 0 && last < size() ? heights[last] : 0); i > 0 && left >= heights[i - 1]; i--)
      left -= heights[i - 1];
    return i;
  }
  void show(int from) {
    first = std::min(std::max(from, 0), pageEnding(size() - 1));
    end = first;
    for (int left = room; end < size() && (end == first || heights[end] <= left); end++) left -= heights[end];
  }
  // One item stays visible, to follow the thread.
  void down() { show(std::max(first + 1, end - 1)); }
  void up() { show(std::min(first - 1, pageEnding(first))); }
};

class Mesh : public App {
 public:
  void onInit(lv_obj_t *root) override {
    root_ = root;
    lv_obj_update_layout(root);  // its height is used to place the elements
    if (messaging::status().consent == Consent::Unasked) view_ = View::Consent;
    build();
  }

  // Gestures only change the state: the page is rebuilt here, once.
  void onUpdate() override {
    if (keyboard_) {
      const ui::Keyboard::Outcome outcome = keyboard_->update();
      if (outcome == ui::Keyboard::Outcome::Editing) return;
      if (outcome == ui::Keyboard::Outcome::Confirmed)
        typed(keyboard_->text());
      else
        keep();
      keyboard_.reset();
      stale_ = true;
    }
    if (stale_)
      build();
    else if (outdated() && lv_tick_elaps(loadedAt_) >= kRefreshMs)
      refresh();
  }

  void onExit() override {
    keep();
    keyboard_.reset();
  }
  bool busy() const override { return stale_ || (!keyboard_ && outdated()); }

 private:
  // The first three have tabs.
  enum class View { Messages, Nodes, Status, Talk, Node, Settings, Forget, Consent };
  enum class Entry { Text, Name, Channel };

  bool outdated() const { return messaging::revision() != revision_; }

  // --- Update ---

  void load() {
    revision_ = messaging::revision();
    loadedAt_ = lv_tick_get();
    status_ = messaging::status();
    switch (view_) {
      case View::Messages:
        conversations_ = messaging::conversations();
        list_.heights.assign(conversations_.size(), kRowHeight);
        list_.room = bodyHeight() - kNoticeHeight;
        list_.show(list_.first);
        break;
      case View::Nodes:
        test_ = messaging::test();
        peers_ = messaging::peers();
        group();
        break;
      case View::Status:
        reception_ = messaging::reception();
        break;
      case View::Talk:
      case View::Forget:
        loadTalk();
        break;
      case View::Node:
        test_ = messaging::test();
        for (const Peer &p : messaging::peers())
          if (p.id == peer_.id) peer_ = p;
        break;
      case View::Settings:
      case View::Consent:
        break;
    }
  }

  // What the page shows: no need to rebuild it if nothing changed. Without the notice, which has its own label.
  std::string content() const {
    std::string s;
    const auto add = [&](const std::string &text) { s += text + '\n'; };
    switch (view_) {
      case View::Messages:
        add(std::to_string(list_.size() > list_.room / kRowHeight ? list_.size() : 0));
        for (int i = list_.first; i < list_.end; i++) {
          const Conversation &c = conversations_[i];
          add(std::to_string(c.id) + c.name);
          add(c.preview);
          add(std::to_string(c.unread) + when(c.at) + (c.draft ? "d" : ""));
        }
        break;
      case View::Nodes:
        add(std::to_string(nodes_.first) + " " + std::to_string(nodes_.end < nodes_.size() ? nodes_.size() : 0));
        for (int i = nodes_.first; i < nodes_.end; i++)
          add(items_[i].title + details(items_[i].peer) + (items_[i].peer ? items_[i].peer->key : ""));
        break;
      case View::Talk:
        add(std::to_string(talk_.first > 0) + std::to_string(talk_.end < talk_.size()));
        for (int i = talk_.first; i < talk_.end; i++) add(std::to_string(messages_[i].id));
        break;
      case View::Node:
        add(nameOf(peer_) + details(&peer_) + position());
        add(testText());
        break;
      // The counters alone are not worth a refresh: a touch on the tab brings them up to date.
      case View::Status:
        add(announcement() + status_.name + std::to_string(reception_.repeaters));
        break;
      case View::Settings:
      case View::Forget:
      case View::Consent:
        break;
    }
    add(std::to_string(status_.powerDbm) + (french() ? "fr" : "") + status_.name +
        std::to_string(static_cast<int>(status_.consent)));
    return s;
  }

  void refresh() {
    load();
    if (content() != drawn_) return draw();
    if (noticeLabel_) ui::setText(noticeLabel_, notice().c_str());
    if (view_ != View::Talk) return;
    for (int i = talk_.first; i < talk_.end; i++) ui::setText(details_[i - talk_.first], detail(messages_[i]).c_str());
  }

  void build() {
    load();
    draw();
  }

  void draw() {
    stale_ = false;
    drawn_ = content();
    lv_obj_clean(root_);
    noticeLabel_ = nullptr;
    switch (view_) {
      case View::Messages:
        return drawMessages();
      case View::Nodes:
        return drawNodes();
      case View::Status:
        return drawStatus();
      case View::Talk:
        return drawTalk();
      case View::Node:
        return drawNode();
      case View::Settings:
        return drawSettings();
      case View::Forget:
        return drawForget();
      case View::Consent:
        return drawConsent();
    }
  }

  void go(View view) {
    view_ = view;
    notice_.clear();
    stale_ = true;
  }
  template <View Target>
  void open() {
    go(Target);
  }

  void report(Result result, const char *success = "") {
    notice_ = result == Result::Ok ? success : messaging::describe(result);
    stale_ = true;
  }

  // True if transmitting is allowed; otherwise offers to enable it.
  bool mayTransmit() {
    if (messaging::status().consent == Consent::Granted) return true;
    back_ = view_;
    go(View::Consent);
    return false;
  }

  // --- Elements ---

  template <void (Mesh::*Action)()>
  static void on(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    if (!self->stale_) (self->*Action)();
  }

  int height() const { return lv_obj_get_height(root_); }
  int bodyHeight() const { return height() - kTabHeight; }

  lv_obj_t *button(const char *text, lv_event_cb_t action, int x, int y, int width) {
    lv_obj_t *b = ui::button(root_, text, action, this);
    lv_obj_set_width(b, width);
    lv_obj_set_pos(b, x, y);
    return b;
  }

  // Single line, never wider than its place.
  lv_obj_t *line(const lv_font_t *font, const char *text, int x, int y, int width, lv_obj_t *parent = nullptr) {
    lv_obj_t *l = ui::label(parent ? parent : root_, font, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, width, lv_font_get_line_height(font));
    lv_obj_set_pos(l, x, y);
    return l;
  }

  // Returns the height.
  int paragraph(const lv_font_t *font, const std::string &text, int y) {
    lv_obj_t *l = ui::label(root_, font, text.c_str());
    lv_obj_set_width(l, kInner);
    lv_obj_set_style_text_line_space(l, 6, 0);
    lv_obj_set_pos(l, kMargin, y);
    lv_obj_update_layout(l);
    return lv_obj_get_height(l);
  }

  // A gray caption and its value below. Returns the height.
  int field(const char *caption, const std::string &value, int y) {
    lv_obj_set_style_text_color(line(&font_ui_22, caption, kMargin, y, kInner), lv_color_hex(0x444444), 0);
    return 28 + paragraph(&font_ui_24, value, y + 28) + 12;
  }

  void rule(lv_obj_t *parent, int x, int y, int width, int thickness = 1) {
    lv_obj_t *r = ui::box(parent);
    lv_obj_set_size(r, width, thickness);
    lv_obj_set_pos(r, x, y);
    lv_obj_set_style_bg_color(r, thickness > 1 ? lv_color_black() : lv_color_hex(0x888888), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
  }

  void showNotice(int y) { noticeLabel_ = line(&font_ui_22, notice().c_str(), kMargin, y, kInner); }

  void head(const std::string &title, lv_event_cb_t action, int width = 540 - 90 - kMargin) {
    ui::head(root_, title.c_str(), width, action, this);
  }

  // The active tab brings its page up to date.
  void tabs() {
    static const char *const kNames[] = {"Messages", "Nodes", "Status"};
    static constexpr lv_event_cb_t kActions[] = {on<&Mesh::open<View::Messages>>, on<&Mesh::open<View::Nodes>>,
                                                 on<&Mesh::open<View::Status>>};
    for (int i = 0; i < 3; i++) {
      lv_obj_t *tab = ui::tab(root_, kNames[i], i * 180, bodyHeight(), 180, i == static_cast<int>(view_));
      lv_obj_add_flag(tab, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(tab, kActions[i], LV_EVENT_CLICKED, this);
    }
  }

  // The list or conversation on screen.
  Pager &pager() { return view_ == View::Messages ? list_ : view_ == View::Nodes ? nodes_ : talk_; }
  static bool overflows(const Pager &p) { return p.sum(0, p.size()) > p.room; }
  static int listWidth(const Pager &p) { return overflows(p) ? kScrollX : 540; }

  void scrollBar(const Pager &p, int y) {
    const int total = p.sum(0, p.size()), above = p.sum(0, p.first);
    ui::scroll(root_, kScrollX, y + 4, p.room - 8, above, p.end == p.size() ? total - above : p.sum(p.first, p.end),
               total, on<&Mesh::up>, on<&Mesh::down>, this);
  }
  void up() {
    pager().up();
    notice_.clear();
    stale_ = true;
  }
  void down() {
    pager().down();
    notice_.clear();
    stale_ = true;
  }

  std::string notice() const {
    if (!notice_.empty()) return notice_;
    if (view_ == View::Messages) {
      if (!status_.radio) return hal::radioWanted() ? "The radio does not answer" : "The radio is off";
      if (status_.consent != Consent::Granted) return "Listening, transmission disabled";
      if (status_.airtimeMs + messaging::airtimeMs(255) > status_.airtimeLimitMs) return "Listening, airtime used up";
      return "Listening, transmission enabled";
    }
    if (view_ == View::Talk) {
      int below = 0;
      for (int i = talk_.end; i < talk_.size(); i++) below += messages_[i].unread;
      return below ? format("%d new below", below) : "";
    }
    if (view_ == View::Nodes) {
      if (!test_.peer && test_.state != Test::None) return searchText();
      return peers_.empty() ? "" : format("%d heard, last heard first", static_cast<int>(peers_.size()));
    }
    return "";
  }

  // --- Conversation list ---

  void drawMessages() {
    tabs();
    showNotice(8);
    int y = kNoticeHeight;
    for (int i = list_.first; i < list_.end; i++, y += kRowHeight) row(i, y, listWidth(list_));
    scrollBar(list_, kNoticeHeight);
    if (conversations_.size() == 1 && !conversations_[0].at)
      paragraph(&font_ui_24,
                "Your contacts will appear here when their device announces itself.\n\n"
                "To let them see you, tap \"Announce\" in the Status tab.",
                y + 40);
  }

  lv_obj_t *listRow(int y, int width, int height, lv_event_cb_t action, int index) {
    lv_obj_t *box = ui::box(root_);
    lv_obj_set_size(box, width, height);
    lv_obj_set_pos(box, 0, y);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(box, reinterpret_cast<void *>(static_cast<intptr_t>(index)));
    lv_obj_add_event_cb(box, action, LV_EVENT_CLICKED, this);
    rule(box, kMargin, height - 1, width - 2 * kMargin);
    return box;
  }

  // An index stays right as long as the page shows the same thing; the lists themselves are read again behind it.
  static int indexOf(lv_event_t *e) {
    return static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
  }

  void row(int index, int y, int width) {
    const Conversation &c = conversations_[index];
    lv_obj_t *box = listRow(y, width, kRowHeight, onRow, index);
    line(&font_ui_32, c.name, kMargin, 12, width - 150, box);
    lv_obj_align(ui::label(box, &font_ui_22, when(c.at).c_str()), LV_ALIGN_TOP_RIGHT, -kMargin, 18);
    const std::string preview = c.draft      ? std::string("Draft: ") + c.preview
                                : *c.preview ? c.preview
                                : c.channel  ? "No messages"
                                             : "New contact";
    line(&font_ui_22, preview.c_str(), kMargin, 62, width - 2 * kMargin - (c.unread ? 80 : 0), box);
    if (!c.unread) return;
    lv_obj_t *badge = ui::box(box);
    lv_obj_set_size(badge, 60, 36);
    lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -kMargin, 56);
    lv_obj_set_style_radius(badge, 18, 0);
    lv_obj_set_style_bg_color(badge, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_t *count = ui::label(badge, &font_ui_24, std::to_string(c.unread).c_str());
    lv_obj_set_style_text_color(count, lv_color_white(), 0);
    lv_obj_center(count);
  }

  static void onRow(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    if (self->stale_) return;
    self->openTalk(self->conversations_[indexOf(e)]);
  }

  void openTalk(const Conversation &c) {
    talkBack_ = view_;
    talking_ = c;
    opening_ = true;
    go(View::Talk);
  }

  // --- Conversation ---

  int blockHeight(const Message &m, int width) const {
    lv_point_t size;
    lv_txt_get_size(&size, m.text, &font_ui_24, 0, 0, width, LV_TEXT_FLAG_NONE);
    return lv_font_get_line_height(&font_ui_22) + 4 + size.y + 20 + (m.id == firstNew_ ? kNewHeight : 0);
  }
  void measure(int width) {
    talk_.heights.clear();
    for (const Message &m : messages_) talk_.heights.push_back(blockHeight(m, width));
  }
  int talkWidth() const { return overflows(talk_) ? kScrollX - 2 * kMargin : kInner; }

  // Opens at the first unread message. Then the page only moves by itself if it shows the end.
  void loadTalk() {
    const bool atEnd = opening_ || talk_.end == talk_.size();
    const uint32_t top = !atEnd ? messages_[talk_.first].id : UINT32_MAX;
    messages_ = messaging::messages(talking_.id);
    draft_ = messaging::draft(talking_.id);
    uint32_t start = top;
    if (atEnd) {
      for (const Message &m : messages_)
        if (m.unread && start == UINT32_MAX) start = m.id;
      if (opening_) firstNew_ = start;
    }
    opening_ = false;

    talk_.room = height() - kHeadHeight - kNoticeHeight - kFootHeight;
    measure(kInner);
    if (overflows(talk_)) measure(talkWidth());  // room for the scroll bar
    int first = 0;
    while (first < talk_.size() && messages_[first].id < start) first++;
    talk_.show(first);
    if (view_ != View::Talk) return;
    for (int i = 0; i < talk_.end; i++)
      if (messages_[i].unread) return messaging::markRead(talking_.id, messages_[talk_.end - 1].id);
  }

  static std::string detail(const Message &m) {
    std::string s = m.state != State::Received ? "Me" : m.author;
    const std::string at = when(m.at);
    if (!at.empty()) s += (s.empty() ? "" : " · ") + at;
    const std::string repeats = m.repeats ? format(", repeated by %d", m.repeats) : "";
    switch (m.state) {
      case State::Received:
        return s.empty() ? "Received" : s;
      case State::Pending:
        return s + " · waiting to be sent";
      case State::Sent:
        return s + " · sent" + repeats;
      case State::Delivered:
        return s + " · delivered";
      case State::Failed:
        return s + (m.aired ? " · not confirmed, tap to resend" : " · not sent, tap to resend");
    }
    return s;
  }

  bool removable() const { return !talking_.channel || strcmp(talking_.name, "Public") != 0; }

  void drawTalk() {
    std::string title = talking_.name;
    if (*talking_.key) title += std::string(" (") + talking_.key + ")";
    head(title, on<&Mesh::leaveTalk>, removable() ? 250 : 540 - 90 - kMargin);
    if (removable()) button("Forget…", on<&Mesh::open<View::Forget>>, 540 - kMargin - 160, 8, 160);

    details_.clear();
    int y = kHeadHeight;
    const int width = talkWidth();
    if (messages_.empty()) line(&font_ui_24, "No messages", kMargin, y + 20, kInner);
    for (int i = talk_.first; i < talk_.end; y += talk_.heights[i++]) {
      const Message &m = messages_[i];
      int top = y;
      if (m.id == firstNew_) {
        line(&font_ui_22, "New messages", kMargin, y, 170);
        rule(root_, kMargin + 170, y + 13, width - 170, 2);
        top += kNewHeight;
      }
      lv_obj_t *box = ui::box(root_);
      lv_obj_set_size(box, width + 2 * kMargin, y + talk_.heights[i] - top);
      lv_obj_set_pos(box, 0, top);
      const bool mine = m.state != State::Received;
      if (mine) {  // line on the left: my messages stand out at a glance
        lv_obj_set_style_border_width(box, 6, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_pad_all(box, -6, 0);  // LVGL reserves the border on all four sides
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(box, reinterpret_cast<void *>(static_cast<uintptr_t>(m.id)));
        lv_obj_add_event_cb(box, onMessage, LV_EVENT_CLICKED, this);
      }
      details_.push_back(line(&font_ui_22, detail(m).c_str(), kMargin, 0, width, box));
      lv_obj_set_style_text_color(details_.back(), lv_color_hex(0x444444), 0);
      lv_obj_t *text = ui::label(box, &font_ui_24, m.text);
      lv_obj_set_width(text, width);
      lv_obj_set_pos(text, kMargin, lv_font_get_line_height(&font_ui_22) + 4);
    }
    scrollBar(talk_, kHeadHeight);

    y = height() - kFootHeight + 8;
    showNotice(y - kNoticeHeight + 6);
    if (talk_.end < talk_.size()) button("Latest", on<&Mesh::latest>, kMargin, y, 240);
    button(draft_.empty() ? "Write" : "Finish draft", on<&Mesh::compose>, 280, y, 240);
  }

  static void onMessage(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    const auto id =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
    if (self->stale_) return;
    for (const Message &m : self->messages_)
      if (m.id == id && m.state == State::Failed && self->mayTransmit()) return self->report(messaging::retry(id));
  }

  void leaveTalk() { go(talkBack_); }
  void latest() {
    messaging::markRead(talking_.id);  // skipped on purpose
    talk_.show(talk_.size() - 1);
    notice_.clear();
    stale_ = true;
  }
  void compose() {
    if (!mayTransmit()) return;
    ask(Entry::Text, (std::string("Message to ") + talking_.name).c_str(), "Send", draft_,
        messaging::maxText(talking_.id), "Later");
  }

  void drawForget() {
    const char *name = talking_.name;
    head(format("Forget %s?", name), on<&Mesh::open<View::Talk>>);
    const int count = messages_.size();
    std::string text = "This will be deleted from this device:\n\n";
    text += talking_.channel ? format("• the channel %s\n", name) : format("• the contact %s and its key\n", name);
    text += count ? format("• %d message%s\n", count, plural(count)) : "";
    text += draft_.empty() ? "" : "• the message you started to write\n";
    text += talking_.channel
                ? "\nTo read it again, join the channel with the same name. The messages will not come back."
                : "\nYou will not receive the messages of this person any more, until their device announces "
                  "itself again.";
    paragraph(&font_ui_24, text, kHeadHeight + 8);
    button("Forget", on<&Mesh::forget>, kMargin, height() - 2 * kFootHeight, kInner);
    button("Keep", on<&Mesh::open<View::Talk>>, kMargin, height() - kFootHeight, kInner);
  }
  void forget() {
    messaging::forget(talking_.id);
    go(talkBack_ == View::Node ? View::Nodes : View::Messages);
  }

  // --- Input ---

  void ask(Entry entry, const char *title, const char *confirm, const std::string &text, size_t maxBytes,
           const char *cancel = "Cancel") {
    entry_ = entry;
    keyboard_ = std::make_unique<ui::Keyboard>(root_, title, confirm, text, maxBytes, cancel);
  }

  // A message being typed is never lost.
  void keep() {
    if (!keyboard_ || entry_ != Entry::Text) return;
    const std::string &text = keyboard_->text();
    messaging::setDraft(talking_.id, text.find_first_not_of(' ') == std::string::npos ? "" : text);
  }

  void typed(const std::string &text) {
    if (text.find_first_not_of(' ') == std::string::npos) return keep();
    if (entry_ == Entry::Name) {
      messaging::setName(text.c_str());
    } else if (entry_ == Entry::Channel) {
      const Result result = messaging::joinChannel(text.c_str());
      if (result == Result::Ok)
        go(View::Messages);
      else
        report(result);
    } else {
      const Result result = messaging::send(talking_.id, text.c_str());
      messaging::setDraft(talking_.id, result == Result::Ok ? "" : text);
      if (result == Result::Ok) latest();
      report(result);
    }
  }

  // --- Devices heard ---

  struct Item {
    std::string title;           // of a group, or empty
    const Peer *peer = nullptr;  // in peers_
  };

  void group() {
    static const char *const kTitles[] = {"Last hour", "Last 24 hours", "Older", "Time unknown"};
    const uint32_t now = time(nullptr);
    const auto rank = [now](const Peer &p) {
      return !p.at ? 3 : p.at > now || now - p.at < 3600 ? 0 : now - p.at < 24 * 3600 ? 1 : 2;
    };
    std::stable_sort(peers_.begin(), peers_.end(), [&](const Peer &a, const Peer &b) {
      return rank(a) != rank(b) ? rank(a) < rank(b) : a.at > b.at;
    });
    items_.clear();
    nodes_.heights.clear();
    int last = -1;
    for (const Peer &p : peers_) {
      if (rank(p) != last) {
        items_.push_back({kTitles[last = rank(p)], nullptr});
        nodes_.heights.push_back(kGroupHeight);
      }
      items_.push_back({"", &p});
      nodes_.heights.push_back(kRowHeight);
    }
    nodes_.room = bodyHeight() - kNoticeHeight - kFootHeight - 8;
    nodes_.show(nodes_.first);
  }

  static std::string details(const Peer *p) {
    if (!p) return "";
    std::string s = kindName(p->kind);
    if (p->hops >= 0) s += " · " + wayOf(*p);
    if (p->rssi) s += format(" · %d dBm", p->rssi);
    return s + "\n" + nameOf(*p) + when(p->at);
  }

  std::string searchText() const {
    const std::string at = test_.at ? " " + whenExactly(test_.at) : "";
    switch (test_.state) {
      case Test::Queued:
      case Test::Waiting:
        return "Searching, about 10 seconds…";
      case Test::Answered:
        return format("Search%s: %d answer%s", at.c_str(), test_.found, plural(test_.found));
      case Test::Silent:
        return "Search" + at + ": no answer";
      default:
        return "The search could not be sent";
    }
  }

  void drawNodes() {
    tabs();
    showNotice(8);
    int y = kNoticeHeight;
    const int width = listWidth(nodes_);
    for (int i = nodes_.first; i < nodes_.end; y += nodes_.heights[i++]) {
      const Item &item = items_[i];
      if (!item.peer) {
        lv_obj_set_style_text_color(line(&font_ui_22, item.title.c_str(), kMargin, y + 10, 300), lv_color_hex(0x444444),
                                    0);
        rule(root_, kMargin, y + kGroupHeight - 2, width - 2 * kMargin, 2);
        continue;
      }
      lv_obj_t *box = listRow(y, width, kRowHeight, onPeer, i);
      line(&font_ui_32, nameOf(*item.peer).c_str(), kMargin, 12, width - 150, box);
      lv_obj_align(ui::label(box, &font_ui_22, when(item.peer->at).c_str()), LV_ALIGN_TOP_RIGHT, -kMargin, 18);
      const std::string text = details(item.peer);
      line(&font_ui_22, text.substr(0, text.find('\n')).c_str(), kMargin, 62, width - 2 * kMargin, box);
    }
    scrollBar(nodes_, kNoticeHeight);
    if (peers_.empty())
      paragraph(&font_ui_24,
                "Nothing heard yet.\n\nPeople, repeaters and sensors appear here when they announce themselves, "
                "sometimes only once or twice a day.\n\n"
                "\"Search nearby\" asks the repeaters and sensors within direct range to answer now.",
                kNoticeHeight + 20);
    button("Search nearby", on<&Mesh::search>, kMargin, bodyHeight() - kFootHeight + 4, kInner);
  }

  static void onPeer(lv_event_t *e) {
    auto *self = static_cast<Mesh *>(lv_event_get_user_data(e));
    if (self->stale_) return;
    self->peer_ = *self->items_[indexOf(e)].peer;
    self->go(View::Node);
  }

  void search() {
    if (mayTransmit()) report(messaging::search());
  }

  std::string position() const {
    if (!peer_.hasPosition) return "";
    const std::string s = format("%.5f, %.5f", peer_.latitude, peer_.longitude);
    const gps::Status here = gps::status();
    if (here.fixAgeS == UINT32_MAX) return s + "\nTurn on the GPS to know how far it is";
    return s + "\n" + direction(peer_, here.fix) + (here.fixAgeS < 300 ? "" : ", from your last position");
  }

  static std::string signal(float snr) { return format("%s (%.1f dB)", quality(snr), snr); }

  // The last answer, dated. A test in progress or without an answer comes first.
  std::string testText() const {
    if (test_.peer == peer_.id && test_.state != Test::None) {
      if (test_.state == Test::Queued) return "Waiting to be sent…";
      if (test_.state == Test::Waiting) return "Waiting for the answer…";
      if (test_.state == Test::NotSent) return "The test could not be sent";
      if (test_.state == Test::Silent)
        return (test_.at ? "No answer, " + whenExactly(test_.at) : std::string("No answer")) + ". " +
               (peer_.kind == Kind::Person ? "Most devices do not answer tests: a message is a better one."
                : peer_.kind == Kind::Room ? "Many room servers never answer tests."
                : peer_.hops > 0           ? "It is out of reach, or the way has changed."
                                           : "It is out of reach, or does not hear you.");
    }
    if (peer_.snrBack == messaging::kUnknownSnr) return "";
    std::string s = "Answered " + (peer_.testedAt ? whenExactly(peer_.testedAt) : std::string("at an unknown time"));
    if (peer_.testHops > 0) {  // the way may have changed since
      s += peer_.snrThere == messaging::kUnknownSnr ? "\nThe answer reached you: "
                                                    : "\nWeakest hop there: " + signal(peer_.snrThere) + "\nand back: ";
    } else {
      if (peer_.snrThere != messaging::kUnknownSnr) s += "\nIt hears you: " + signal(peer_.snrThere);
      s += "\nYou hear it: ";
    }
    return s + signal(peer_.snrBack);
  }

  void drawNode() {
    head(nameOf(peer_), on<&Mesh::open<View::Nodes>>);
    int y = kHeadHeight + 4;
    y += field("Type and start of the key", std::string(kindName(peer_.kind)) + " · " + peer_.key, y);
    y += field("Last heard", whenExactly(peer_.at) + (peer_.hops < 0 ? "" : ", " + wayOf(peer_)), y);
    if (peer_.rssi)
      y += field(peer_.hops > 0 ? "Signal of the last repeater" : "Signal",
                 format("%s: %d dBm, SNR %.1f dB", quality(peer_.snr), peer_.rssi, peer_.snr), y);
    const std::string place = position();
    if (!place.empty()) y += field("Position it announced", place, y);
    const std::string test = testText();
    if (!test.empty()) y += field("Link test", test, y);

    y = height() - kFootHeight + 8;
    const uint32_t cost = messaging::testCost(peer_.id);
    if (cost) {
      const std::string relayed = peer_.kind == Kind::Person ? ", relayed by all repeaters"
                                  : peer_.hops > 0           ? ", relayed on the way"
                                                             : "";
      button("Test the link", on<&Mesh::testLink>, kMargin, y, kInner);
      y -= 34;
      line(&font_ui_22, format("One %.1f s packet%s", cost / 1000.f, relayed.c_str()).c_str(), kMargin, y, kInner);
    } else {
      y -= 34;
      line(&font_ui_22, peer_.hops > 0 ? "Too far for a link test" : "No link test with this type of device", kMargin,
           y + 60, kInner);
    }
    if (peer_.kind == Kind::Person) button("Write", on<&Mesh::writeToPeer>, kMargin, y -= 88, kInner);
    showNotice(y - 34);
  }

  void testLink() {
    if (mayTransmit()) report(messaging::testLink(peer_.id));
  }
  void writeToPeer() {
    const Result result = messaging::addContact(peer_.id);
    if (result != Result::Ok) return report(result);
    for (const Conversation &c : messaging::conversations())
      if (c.id == peer_.id) return openTalk(c);
  }

  // --- Status ---

  std::string verdict() const {
    if (!status_.radio)
      return hal::radioWanted() ? "The radio does not answer: restart the device."
                                : "The radio is off: nothing is received.";
    const messaging::Reception &r = reception_;
    if (r.repeaters)
      return format("%d repeater%s heard in the last hour, best %d dBm: %s reception.", r.repeaters,
                    plural(r.repeaters), r.rssi, quality(r.snr));
    if (r.heardLately) return "No repeater heard in the last hour, but other devices are within range.";
    return std::string(r.heard ? "Nothing heard in the last hour." : "Nothing heard yet.") +
           " Try a higher or more open place.";
  }

  std::string announcement() const {
    const messaging::Reception &r = reception_;
    if (!r.announced) return "none since the device started";
    if (r.announcement == State::Pending) return "queued";
    if (r.announcement == State::Failed) return "not sent";
    return "sent " + (r.announcedAt ? whenExactly(r.announcedAt) : "") +
           (r.repeats ? format(", repeated by %d", r.repeats) : "");
  }

  void drawStatus() {
    tabs();
    int y = 14;
    y += paragraph(&font_ui_32, verdict(), y) + 12;
    if (status_.radio) {
      const hal::RadioStats radio = hal::radioStats();
      std::string received = format("%u packet%s, %u damaged", static_cast<unsigned>(radio.packets),
                                    plural(radio.packets), static_cast<unsigned>(radio.errors));
      if (radio.packets)
        received +=
            "\nLast one" + (reception_.at ? " " + whenExactly(reception_.at) : "") + format(": %.0f dBm", radio.rssi);
      if (reception_.noise) received += format("\nBackground noise: %d dBm", reception_.noise);
      y += field("Received since the start", received, y);
      y += field("Your last announcement", notice_.empty() ? announcement() : notice_, y);
    }
    y += field("Airtime used in the last hour",
               format("%.1f s of the %u s allowed by law", status_.airtimeMs / 1000.f,
                      static_cast<unsigned>(status_.airtimeLimitMs / 1000)),
               y);
    y += field("You", std::string(status_.name) + "\nKey " + status_.key + "…", y);
    y += field("Radio settings",
               format("%.3f MHz, %.1f kHz, SF%d, %d dBm\n", messaging::kFreqMhz, messaging::kBandwidthKhz,
                      messaging::kSpreading, status_.powerDbm) +
                   (status_.consent == Consent::Granted ? "Transmission on" : "Read only: nothing is sent") +
                   (french() ? ", region France" : ""),
               y);
    y = bodyHeight() - kFootHeight + 4;
    if (!status_.radio) showNotice(y - 34);
    button("Announce", on<&Mesh::announce>, kMargin, y, 240);
    button("Settings", on<&Mesh::open<View::Settings>>, 280, y, 240);
  }

  void announce() {
    if (mayTransmit()) report(messaging::announce());
  }

  // --- Settings ---

  void drawSettings() {
    head("MeshCore settings", on<&Mesh::open<View::Status>>);
    int y = kHeadHeight + 8;
    const auto option = [&](const std::string &label, lv_event_cb_t action) {
      button(label.c_str(), action, kMargin, y, kInner);
      y += 92;
    };
    option(std::string("Name: ") + status_.name, on<&Mesh::rename>);
    option(status_.consent == Consent::Granted ? "Transmission: on" : "Transmission: off", on<&Mesh::toggleTransmit>);
    option(format("Power: %d dBm", status_.powerDbm), on<&Mesh::nextPower>);
    option(french() ? "Region: France (#fr)" : "Region: None", on<&Mesh::nextRegion>);
    option("Join a # channel…", on<&Mesh::joinChannel>);
    option(hal::radioWanted() ? "Radio: on…" : "Radio: off…", [](lv_event_t *) { app_manager::open(radioPower); });
    y += 4 + paragraph(&font_ui_22,
                       "With a region, what you send goes further through the French repeaters, but the ones that do "
                       "not know it drop your messages: go back to None if nothing gets through.",
                       y + 4);
    showNotice(y + 12);
  }

  bool french() const { return status_.region == messaging::Region::France; }
  void nextRegion() {
    messaging::setRegion(french() ? messaging::Region::None : messaging::Region::France);
    stale_ = true;
  }

  void rename() { ask(Entry::Name, "Name shown to others", "OK", status_.name, messaging::kNameSize - 1); }
  void joinChannel() { ask(Entry::Channel, "Channel name, without #", "OK", "", messaging::kNameSize - 2); }
  void toggleTransmit() {
    if (!mayTransmit()) return;
    messaging::setTransmit(false);
    stale_ = true;
  }
  void nextPower() {
    int next = messaging::kPowers[0];
    for (const int dbm : messaging::kPowers)
      if (dbm > status_.powerDbm) {
        next = dbm;
        break;
      }
    messaging::setPower(next);
    stale_ = true;
  }

  // --- Consent ---

  void drawConsent() {
    line(&font_ui_32, "Enable transmission?", kMargin, 30, kInner);
    paragraph(&font_ui_24,
              "The 868 MHz antenna is inside the case: nothing to connect.\n\n"
              "With transmission on, the board sends your messages, your announcements, the tests you ask for and "
              "acknowledgements. It does not repeat other people's messages.\n\n"
              "In read-only mode you receive messages but nothing is sent: nobody knows that you read them.\n\n"
              "You can change this in the MeshCore settings.",
              100);
    button("Enable transmission", on<&Mesh::accept>, kMargin, height() - 2 * kFootHeight, kInner);
    button("Read only", on<&Mesh::refuse>, kMargin, height() - kFootHeight, kInner);
  }

  void accept() {
    messaging::setTransmit(true);
    go(back_);
  }
  void refuse() {
    messaging::setTransmit(false);
    go(back_);
  }

  lv_obj_t *root_ = nullptr, *noticeLabel_ = nullptr;
  View view_ = View::Messages, back_ = View::Messages, talkBack_ = View::Messages;
  bool stale_ = false;  // page to rebuild
  std::string drawn_, notice_;
  uint32_t revision_ = 0, loadedAt_ = 0;
  messaging::Status status_ = {};
  messaging::Reception reception_ = {};
  Test test_ = {};

  std::vector<Conversation> conversations_;
  Pager list_;

  std::vector<Peer> peers_;
  std::vector<Item> items_;
  Pager nodes_;
  Peer peer_ = {};

  Conversation talking_ = {};
  bool opening_ = false;
  uint32_t firstNew_ = UINT32_MAX;  // first unread message when the conversation was opened
  std::vector<Message> messages_;
  Pager talk_;
  std::vector<lv_obj_t *> details_;

  std::unique_ptr<ui::Keyboard> keyboard_;
  Entry entry_ = Entry::Text;
  std::string draft_;
};

}  // namespace

const AppInfo mesh = {"MeshCore", "\xEF\x94\x99", []() -> App * { return new Mesh; }};

}  // namespace apps
