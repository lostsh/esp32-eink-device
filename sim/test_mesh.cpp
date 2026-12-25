// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "mesh/service.h"
#include "mesh_sim.h"
#include "mesh_test.h"
#include "sim.h"
#include "ui/keyboard.h"
#include "ui/ui.h"

using namespace messaging;

// --- Keyboard: fast typing, with a panel that blocks everything during each refresh ---

namespace {

struct Press {
  uint32_t from, to;
  lv_point_t at;
};
std::vector<Press> presses;
uint32_t blockedMs = 0;
void (*realFlush)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);

lv_point_t keyPoint(const std::string &c) {
  static const char *const kRows[] = {"éèêàâùçôî'", "azertyuiop", "qsdfghjklm"};
  for (int row = 0; row < 3; row++) {
    int column = 0;
    for (const char *p = kRows[row]; *p; column++) {
      const int n = (*p & 0xE0) == 0xC0 ? 2 : 1;
      if (c == std::string(p, n))
        return {static_cast<lv_coord_t>(27 + 54 * column), static_cast<lv_coord_t>(537 + 94 * row)};
      p += n;
    }
  }
  static const std::string kThird = "wxcvbn-";
  if (c != " " && kThird.find(c) != std::string::npos)
    return {static_cast<lv_coord_t>(81 + 27 + 54 * kThird.find(c)), 819};
  if (c == "SHIFT") return {40, 819};
  if (c == "DEL") return {500, 819};
  if (c == "123") return {40, 913};
  if (c == ",") return {108, 913};
  if (c == ".") return {378, 913};
  if (c == "?") return {432, 913};
  if (c == "!") return {500, 913};
  return {240, 913};  // space
}

// Types `text` in one go: `down` ms pressed, `up` ms between two keys.
void typeText(const std::string &text, int down, int up) {
  presses.clear();
  uint32_t at = lv_tick_get() + 50;
  for (size_t i = 0; i < text.size();) {
    size_t n = 1;
    while (i + n < text.size() && (text[i + n] & 0xC0) == 0x80) n++;
    presses.push_back({at, at + down, keyPoint(text.substr(i, n))});
    at += down + up;
    i += n;
  }
  lv_indev_drv_t *input = lv_indev_get_next(nullptr)->driver;
  lv_disp_drv_t *output = lv_disp_get_default()->driver;
  const auto realRead = input->read_cb;
  realFlush = output->flush_cb;
  input->read_cb = [](lv_indev_drv_t *, lv_indev_data_t *data) {
    static lv_point_t last;
    data->state = LV_INDEV_STATE_RELEASED;
    for (const Press &p : presses) {
      if (lv_tick_get() < p.from || lv_tick_get() >= p.to) continue;
      data->state = LV_INDEV_STATE_PRESSED;
      last = p.at;
    }
    data->point = last;
  };
  output->flush_cb = [](lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px) {
    const bool lastPart = lv_disp_flush_is_last(drv);
    realFlush(drv, area, px);
    if (lastPart) lv_tick_inc(blockedMs);
  };
  while (lv_tick_get() < at + 300) run(5);
  input->read_cb = realRead;
  output->flush_cb = realFlush;
}

void testKeyboard() {
  // The keyboard goes into the app on screen; the launcher ignores it, so it is driven from here.
  lv_obj_t *root = ui::box(lv_scr_act());
  lv_obj_set_pos(root, 0, 84);
  lv_obj_set_size(root, 540, 876);
  static std::unique_ptr<ui::Keyboard> keyboard;
  keyboard = std::make_unique<ui::Keyboard>(root, "Test", "OK", "", 44);
  lv_timer_t *timer = lv_timer_create([](lv_timer_t *) { keyboard->update(); }, 5, nullptr);
  run(100);
  blockedMs = 70;
  int before = refreshes;
  const std::string sentence = "les filles d'été sont allées à la mer";
  typeText(sentence, 80, 60);
  check(keyboard->text() == sentence, "keyboard: 7 letters per second, none lost despite the refreshes");
  if (keyboard->text() != sentence) printf("       \"%s\"\n", keyboard->text().c_str());
  check(refreshes - before <= 8 && shows((sentence + "|").c_str()),
        "keyboard: the display follows without refreshing on every letter");
  printf("       %d refreshes for 37 characters\n", refreshes - before);
  typeText("éééé", 80, 200);
  check(keyboard->text() == sentence + "é", "keyboard: limit counted in bytes, not letters");
  save("mesh-keyboard-full");
  blockedMs = 0;
  before = refreshes;
  run(20000);
  check(refreshes == before, "keyboard: no refresh at rest");
  lv_timer_del(timer);
  keyboard = std::make_unique<ui::Keyboard>(root, "Test", "OK", "aé", 40);
  timer = lv_timer_create([](lv_timer_t *) { keyboard->update(); }, 5, nullptr);
  const lv_point_t erase = keyPoint("DEL"), shift = keyPoint("SHIFT"), e = keyPoint("é"), z = keyPoint("z");
  tap(erase.x, erase.y);
  check(keyboard->text() == "a", "keyboard: delete removes a whole character");
  before = refreshes;
  tap(shift.x, shift.y);
  check(refreshes == before + 1, "keyboard: shift, a single refresh");
  tap(e.x, e.y);
  tap(z.x, z.y);
  check(keyboard->text() == "aÉz", "keyboard: accented capital, for one letter only");
  tap(shift.x, shift.y);
  tap(shift.x, shift.y);
  tap(z.x, z.y);
  tap(z.x, z.y);
  save("mesh-keyboard-shift");
  check(keyboard->text() == "aÉzZZ", "keyboard: caps lock");
  tap(40, 913);
  save("mesh-keyboard-digits");
  tap(27, 537);
  tap(40, 819);
  save("mesh-keyboard-rare");
  tap(27 + 54 * 5, 537);
  check(keyboard->text() == "aÉzZZ1œ", "keyboard: pages of digits and rare characters");
  tap(420, 134);
  check(keyboard->update() == ui::Keyboard::Outcome::Confirmed, "keyboard: confirmation");
  lv_timer_del(timer);
  keyboard.reset();
  lv_obj_del(root);
  run(100);
}

// --- The app ----------------------------------------------------------------

constexpr int kFoot = 914;

void home() {
  homeFlag = true;
  run(300);
}
void type(const char *text) {
  blockedMs = 0;
  typeText(text, 60, 60);
}
void openRow(int row) { tap(200, 178 + 108 * row); }
void back() { tap(45, 130); }

void testApp() {
  ether.hears = [](int, int) { return true; };
  tap(400, 300);
  check(shows("Enable transmission") && shows("868 MHz antenna"), "mesh: consent is requested on first opening");
  save("mesh-1-consent");
  tap(270, 906);
  check(shows("transmission disabled") && shows("Public"), "mesh: read only, the Public channel is there");
  save("mesh-2-empty");

  Device alice("Alice"), hugo("Hugo Lefèvre"), camille("Camille");
  int before = refreshes;
  alice.node.announce();
  run(6000);
  check(shows("Alice") && refreshes == before + 1, "mesh: new contact shown, a single refresh");
  hugo.node.announce();
  run(6000);
  camille.node.announce();
  run(6000);
  before = refreshes;
  run(60000);
  check(refreshes == before, "mesh: list, no refresh at rest");

  const int sentBefore = me().sentAt.size();
  tap(140, kFoot);
  check(shows("Enable transmission"), "mesh: \"Announce\" without consent asks for it again");
  tap(270, 814);
  check(shows("transmission enabled") && static_cast<int>(me().sentAt.size()) == sentBefore,
        "mesh: accepting sends nothing by itself");
  tap(140, kFoot);
  run(8000);
  check(shows("Announcement sent") && conversationNamed(alice.node, status().name),
        "mesh: announcement received by the others");
  tap(140, kFoot);
  check(shows("wait a minute"), "mesh: announcement too soon refused, with the reason");

  openRow(1);
  check(shows("No messages") && shows("Alice ("), "mesh: conversation opened");
  tap(440, kFoot);
  check(shows("Message to Alice") && shows("0/160"), "mesh: keyboard opened");
  type("on se retrouve à midi ?");
  save("mesh-3-typing");
  before = refreshes;
  tap(420, 134);
  check(shows("on se retrouve à midi ?") && shows("pending") && refreshes == before + 1,
        "mesh: message shown, a single refresh");
  run(15000);
  check(shows("delivered"), "mesh: the state changes to \"delivered\"");
  const Id fromAlice = conversationNamed(alice.node, status().name);
  check(alice.node.messages(fromAlice).size() == 1, "mesh: only once at Alice's");
  alice.node.send(fromAlice, "Oui, devant la gare. J'apporte le plan et les piles, prends ta lampe !");
  run(15000);
  check(shows("devant la gare") && unread() == 0, "mesh: answer shown, read right away");
  ether.hears = [](int, int) { return false; };
  tap(440, kFoot);
  type("ok");
  tap(420, 134);
  run(90000);
  check(shows("failed, tap"), "mesh: failure shown");
  save("mesh-4-conversation");
  ether.hears = [](int, int) { return true; };
  tap(200, 178 + 200);
  run(20000);
  check(!shows("failed, tap"), "mesh: tapping the failed message resends it");
  before = refreshes;
  run(60000);
  check(refreshes == before, "mesh: conversation, no refresh at rest");
  back();

  hugo.node.joinChannel("rando");
  const Id publicId = conversationNamed(hugo.node, "Public");
  hugo.node.send(publicId, "Bonjour à tous, premier essai depuis le col de la Croix");
  run(8000);
  camille.node.announce();
  run(8000);
  me().node.announce();
  run(8000);
  camille.node.send(conversationNamed(camille.node, status().name), "Tu me reçois ? Je suis au refuge.");
  run(12000);
  check(unread() == 2 && shows("Je suis au refuge") && shows("premier essai"),
        "mesh: unread counts and previews in the list");
  save("mesh-5-list");
  homeFlag = true;
  run(200);
  check(shows("2 unread"), "mesh: unread count shown on the home screen");
  save("mesh-10-home");
  tap(400, 300);

  // Long conversation.
  for (int i = 1; i <= 25; i++) {
    hugo.node.send(publicId,
                   ("Message " + std::to_string(i) +
                    (i % 3 ? "" : ", un peu plus long que les autres pour occuper deux ou trois lignes de l'écran"))
                       .c_str());
    ether.run(12000);
  }
  run(2000);
  check(unread() == 27, "mesh: 27 unread");
  openRow(0);
  check(shows("Message 25") && !shows("Message 1,") && unread() == 1, "mesh: most recent first, marked as read");
  save("mesh-6-public");
  before = refreshes;
  tap(95, kFoot);
  check(!shows("Message 25") && refreshes == before + 1, "mesh: older page");
  hugo.node.send(publicId, "Arrivé pendant la lecture");
  before = refreshes;
  run(10000);
  check(refreshes == before && unread() == 2, "mesh: reading old messages is not disturbed by a new one");
  for (int i = 0; i < 6; i++) tap(95, kFoot);
  check(shows("premier essai"), "mesh: up to the very first message");
  for (int i = 0; i < 8; i++) tap(265, kFoot);
  check(shows("Arrivé pendant") && unread() == 1, "mesh: back to the most recent");
  back();

  tap(400, kFoot);
  check(shows("Power: 14 dBm") && shows("of the 360 s"), "mesh: settings");
  save("mesh-7-settings");
  tap(270, 406);
  check(shows("Power: 17 dBm"), "mesh: next power level");
  tap(270, 222);
  for (int i = 0; i < 12; i++) tap(500, 819);
  type("béa");
  tap(420, 134);
  check(shows("Name: béa") && !strcmp(status().name, "béa"), "mesh: name changed");
  tap(270, 498);
  type("rando");
  tap(420, 134);
  check(shows("#rando"), "mesh: channel joined");
  hugo.node.send(conversationNamed(hugo.node, "#rando"), "Départ à 8 h \xF0\x9F\xA5\xBE");
  run(8000);
  check(shows("Départ à 8 h"), "mesh: message received on this channel");
  openRow(0);
  save("mesh-8-emoji");
  tap(440, 130);
  check(shows("Sure?"), "mesh: forgetting asks for confirmation");
  tap(440, 130);
  check(!shows("#rando") && shows("Public"), "mesh: channel left");
  tap(400, kFoot);
  tap(270, 314);
  check(shows("Transmission: off") && status().consent == Consent::Refused,
        "mesh: transmission turned off from the settings");
  back();
  const size_t sent = me().sentAt.size();
  alice.node.send(conversationNamed(alice.node, "béa") ? conversationNamed(alice.node, "béa") : fromAlice,
                  "Toujours là ?");
  run(60000);
  check(shows("Toujours là ?") && me().sentAt.size() == sent,
        "mesh: transmission off, message read, no acknowledgement");

  // Dozens of contacts and a hostile name.
  {
    std::vector<std::unique_ptr<Device>> crowd;
    for (int i = 0; i < 20; i++) {
      crowd.push_back(std::make_unique<Device>(("Voisin " + std::to_string(i)).c_str()));
      crowd.back()->node.announce();
      ether.run(3000);
      crowd.pop_back();
    }
  }
  run(3000);
  before = refreshes;
  tap(400, 822);
  check(shows("Voisin") && refreshes == before + 1, "mesh: next page of conversations");
  tap(400, 822);
  tap(400, 822);
  save("mesh-9-end-of-list");
  tap(140, 822);
  home();
  check(shows("Reader"), "mesh: back to the home screen");

  const auto cycle = [] {
    tap(400, 300);
    openRow(0);
    back();
    tap(400, kFoot);
    tap(270, 222);  // keyboard open, then home button
    home();
  };
  cycle();
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 100; i++) cycle();
  check(liveBlocks == blocks, "mesh: no block lost after 100 openings/closings, keyboard included");
}

}  // namespace

void testMesh() {
  testMeshProtocol();
  testKeyboard();
  testApp();
}
