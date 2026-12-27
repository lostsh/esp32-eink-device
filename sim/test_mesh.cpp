// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "gps_sim.h"
#include "hal/hal.h"
#include "hal/rtc.h"
#include "mesh/service.h"
#include "mesh_sim.h"
#include "mesh_test.h"
#include "power_sim.h"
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

constexpr int kFoot = 914, kAbove = 814, kTabs = 918;  // centers of the lowest buttons and of the tabs
constexpr int kTabFoot = 826;                          // button above the tabs
constexpr int kListUp = 166, kListDown = 834, kNodesUp = 166, kNodesDown = 734, kTalkUp = 218, kTalkDown = 786;
constexpr int kScroll = 494;

void home() {
  homeFlag = true;
  run(300);
}
void openMesh() { tap(400, 300); }
void type(const char *text) {
  blockedMs = 0;
  typeText(text, 60, 60);
}
void openRow(int row) { tap(200, 177 + 107 * row); }
void back() { tap(45, 130); }
void tabMessages() { tap(90, kTabs); }
void tabNodes() { tap(270, kTabs); }
void tabStatus() { tap(450, kTabs); }
void option(int row) { tap(270, 222 + 92 * row); }
void confirmKeys() { tap(420, 134); }
void cancelKeys() { tap(120, 134); }

int refreshesDuring(int ms) {
  const int before = refreshes;
  run(ms);
  return refreshes - before;
}

Message lastOf(messaging::Node &node, const char *conversation) {
  const std::vector<Message> all = node.messages(conversationNamed(node, conversation));
  return all.empty() ? Message{} : all.back();
}

void testMessages(Device &alice, Device &hugo, Device &camille) {
  openMesh();
  check(shows("Enable transmission") && shows("868 MHz antenna"), "mesh: consent is requested on first opening");
  save("mesh-01-consent");
  tap(270, kFoot);
  check(shows("transmission disabled") && shows("Public") && shows("Nodes") && shows("Status"),
        "mesh: read only, the Public channel is there, three tabs");
  save("mesh-02-empty");
  tabNodes();
  check(shows("Nothing heard yet"), "mesh: no device heard");
  save("mesh-03-nodes-empty");
  tabStatus();
  check(shows("Nothing heard yet") && shows("none since the device started") && shows("Read only: nothing is sent"),
        "mesh: status before anything is heard");
  save("mesh-04-status-empty");
  tabMessages();

  int before = refreshes;
  alice.node.announce();
  run(6000);
  check(shows("Alice") && refreshes == before + 1, "mesh: new contact shown, a single refresh");
  hugo.node.announce();
  run(6000);
  camille.node.announce();
  run(6000);
  check(!refreshesDuring(60000), "mesh: list, no refresh at rest");

  const int sentBefore = me().sentAt.size();
  tabStatus();
  tap(140, kTabFoot);
  check(shows("Enable transmission"), "mesh: \"Announce\" without consent asks for it again");
  tap(270, kAbove);
  check(shows("Transmission on") && static_cast<int>(me().sentAt.size()) == sentBefore,
        "mesh: accepting sends nothing by itself");
  tap(140, kTabFoot);
  check(shows("queued"), "mesh: announcement queued");
  save("mesh-05-status-queued");
  run(8000);
  check(shows("sent today at 15:") && conversationNamed(alice.node, status().name),
        "mesh: announcement sent, received by the others");
  tap(140, kTabFoot);
  check(shows("wait a minute"), "mesh: announcement too soon refused, with the reason");
  gpsShot("mesh-too-soon");
  tabMessages();

  openRow(1);
  check(shows("No messages") && shows("Alice ("), "mesh: conversation opened");
  save("mesh-06-talk-empty");
  tap(400, kFoot);
  check(shows("Message to Alice") && shows("0/160"), "mesh: keyboard opened");
  type("on se retrouve à midi ?");
  save("mesh-07-typing");
  before = refreshes;
  confirmKeys();
  check(shows("on se retrouve à midi ?") && shows("waiting to be sent") && refreshes == before + 1,
        "mesh: message shown, a single refresh");
  run(15000);
  check(shows("delivered"), "mesh: the state changes to \"delivered\"");
  const Id fromAlice = conversationNamed(alice.node, status().name);
  check(alice.node.messages(fromAlice).size() == 1, "mesh: only once at Alice's");
  alice.node.send(fromAlice, "Oui, devant la gare. J'apporte le plan et les piles, prends ta lampe !");
  run(15000);
  check(shows("devant la gare") && unread() == 0, "mesh: answer shown, read right away");
  ether.hears = [](int, int) { return false; };
  tap(400, kFoot);
  type("ok");
  confirmKeys();
  run(90000);
  check(shows("not confirmed, tap to resend"), "mesh: transmitted but not confirmed, not \"failed\"");
  save("mesh-08-talk");
  ether.hears = [](int, int) { return true; };
  tap(200, 218 + 60 + 91 + 25);
  run(20000);
  check(!shows("tap to resend"), "mesh: tapping the message sends it again");
  check(!refreshesDuring(60000), "mesh: conversation, no refresh at rest");
  back();
}

void testDrafts() {
  openRow(0);
  check(shows("Alice ("), "mesh: last conversation first");
  tap(400, kFoot);
  type("on part à");
  cancelKeys();
  check(shows("Finish draft"), "mesh: leaving the keyboard keeps the text");
  back();
  check(shows("Draft: on part à"), "mesh: draft shown in the list");
  save("mesh-09-draft");
  openRow(0);
  tap(400, kFoot);
  check(shows("on part à|"), "mesh: draft found again");
  type(" huit");
  home();
  check(shows("Reader") && draft(conversationNamed(me().node, "Alice")) == "on part à huit",
        "mesh: draft kept when the home button leaves the keyboard");
  openMesh();
  openRow(0);
  tap(400, kFoot);
  confirmKeys();
  run(15000);
  check(shows("on part à huit") && shows("delivered") && !shows("Finish draft") &&
            draft(conversationNamed(me().node, "Alice")).empty(),
        "mesh: draft sent, then forgotten");
  tap(400, kFoot);
  type("a");
  tap(500, 819);
  cancelKeys();
  check(!shows("Finish draft"), "mesh: emptied text, no draft");
  back();
}

// Falling asleep with the keyboard open.
void testAsleep(Device &hugo) {
  openRow(0);
  tap(400, kFoot);
  type("je dors");
  hugo.node.send(conversationNamed(hugo.node, "Public"), "Debout !");
  powerSim.sleepsAlone = true;
  run(6 * 60000);
  powerSim.sleepsAlone = false;
  check(shows("Hold the side button") && shows("MeshCore: 1 unread, last: Hugo Lefèvre"),
        "mesh: sleep screen, who wrote");
  gpsShot("mesh-asleep");
  powerSim.homeHeld = true;
  run(300);
  check(shows("Draft: je dors") && shows("Listening"), "mesh: draft kept when the device falls asleep");
  setDraft(conversationNamed(me().node, "Alice"), "");
  markRead(conversationNamed(me().node, "Public"));
  run(2000);
}

void testReading(Device &hugo, Device &camille) {
  const Id publicId = conversationNamed(hugo.node, "Public");
  hugo.node.send(publicId, "Bonjour à tous, premier essai depuis le col de la Croix");
  run(8000);
  camille.node.announce();
  run(8000);
  run(60000);
  me().node.announce();
  run(8000);
  camille.node.send(conversationNamed(camille.node, status().name), "Tu me reçois ? Je suis au refuge.");
  run(12000);
  check(unread() == 2 && shows("Je suis au refuge") && shows("premier essai"),
        "mesh: unread counts and previews in the list");
  save("mesh-10-list");
  check(lastSender() == "Camille", "mesh: last sender known");
  home();
  check(shows("2 unread"), "mesh: unread count shown on the home screen");
  save("mesh-11-home");
  openMesh();

  for (int i = 1; i <= 25; i++) {
    hugo.node.send(publicId,
                   ("Message " + std::to_string(i) +
                    (i % 3 ? "" : ", un peu plus long que les autres pour occuper deux ou trois lignes de l'écran"))
                       .c_str());
    ether.run(12000);
  }
  run(2000);
  check(unread() == 27, "mesh: 27 unread");
  int before = refreshes;
  openRow(0);
  check(shows("New messages") && shows("premier essai") && !shows("Message 25") && refreshes == before + 1,
        "mesh: a conversation opens at the first unread message");
  save("mesh-12-first-unread");
  int left = unread() - 1;
  check(left > 10 && left < 26 && shows((std::to_string(left) + " new below").c_str()),
        "mesh: only what is on screen is marked as read, the rest is announced");
  before = refreshes;
  tap(kScroll, kTalkDown);
  check(refreshes == before + 1 && !shows("premier essai") && unread() - 1 < left, "mesh: next page, one refresh");
  save("mesh-13-middle");

  // Every message is seen, and one stays from a page to the next.
  tap(kScroll, kTalkUp);
  check(shows("premier essai"), "mesh: previous page");
  tap(kScroll, kTalkUp);
  bool all = true, thread = true;
  int next = 1;
  std::string kept = "premier essai";
  for (int page = 0; page < 20 && next <= 25; page++) {
    thread = thread && shows(kept.c_str());
    while (next <= 25 && shows(("Message " + std::to_string(next)).c_str())) next++;
    kept = "Message " + std::to_string(next - 1);
    if (next > 25) break;
    before = refreshes;
    tap(kScroll, kTalkDown);
    all = all && refreshes == before + 1;
  }
  check(all && thread && next == 26, "mesh: no message skipped, one kept from a page to the next");
  check(unread() == 1 && !shows("new below"), "mesh: everything read at the end");
  save("mesh-14-end");
  tap(kScroll, kTalkUp);
  before = refreshes;
  const int seen = unread();
  hugo.node.send(publicId, "Arrivé pendant la lecture");
  run(10000);
  check(shows("1 new below") && !shows("Arrivé pendant") && unread() == seen + 1 && refreshes == before + 1,
        "mesh: a new message does not move the page being read, it is announced");
  save("mesh-15-new-below");
  hugo.node.send(publicId, "Puis un autre");
  run(12000);
  check(shows("2 new below"), "mesh: two messages announced");
  tap(140, kFoot);
  check(shows("Puis un autre") && shows("Arrivé pendant") && unread() == 1 && !shows("Latest"),
        "mesh: \"Latest\" goes to the end");
  hugo.node.send(publicId, "Et la suite");
  run(12000);
  check(shows("Et la suite") && unread() == 1, "mesh: at the end, the page follows");
  // As long and wide as the protocol allows.
  hugo.node.send(publicId, std::string(messaging::kTextSize - 1 - strlen("Hugo Lefèvre: "), 'W').c_str());
  run(12000);
  check(shows("WWWWWWWW") && unread() == 1, "mesh: the longest message is shown");
  save("mesh-16-longest");
  back();
}

void testForget(Device &hugo) {
  tabStatus();
  tap(400, kTabFoot);
  check(shows("Power: 14 dBm") && shows("Region: None"), "mesh: settings");
  save("mesh-17-settings");
  option(2);
  check(shows("Power: 17 dBm"), "mesh: next power level");
  option(3);
  check(shows("Region: France") && status().region == Region::France, "mesh: region chosen");
  save("mesh-18-region");
  back();
  check(shows("region France"), "mesh: region recalled in the status");
  tap(400, kTabFoot);
  option(3);
  check(status().region == Region::None, "mesh: and removed");
  option(0);
  for (int i = 0; i < 12; i++) tap(500, 819);
  type("béa");
  confirmKeys();
  check(shows("Name: béa") && !strcmp(status().name, "béa"), "mesh: name changed");
  option(4);
  type("rando");
  confirmKeys();
  check(shows("#rando") && shows("Listening"), "mesh: channel joined");
  hugo.node.joinChannel("rando");
  hugo.node.send(conversationNamed(hugo.node, "#rando"), "Départ à 8 h \xF0\x9F\xA5\xBE");
  run(8000);
  check(shows("Départ à 8 h"), "mesh: message received on this channel");
  check(lastSender() == "Hugo Lefèvre in #rando", "mesh: last sender, with the channel");
  openRow(0);
  save("mesh-19-emoji");
  tap(400, kFoot);
  type("jarrive");
  cancelKeys();
  tap(440, 130);
  check(shows("Forget #rando?") && shows("1 message") && shows("started to write"),
        "mesh: forgetting says what will be deleted");
  save("mesh-20-forget-channel");
  tap(270, kFoot);
  check(shows("Finish draft") && shows("Départ"), "mesh: nothing deleted without confirmation");
  tap(440, 130);
  tap(270, kAbove);
  check(!shows("#rando") && shows("Public"), "mesh: channel left");
  openRow(1);
  tap(440, 130);
  check(shows("and its key"), "mesh: forgetting a person");
  save("mesh-21-forget-person");
  tap(270, kFoot);
  back();
}

void testNodes() {
  Relay repeater, room, sensor;
  room.mesh().forward = false;  // as most of them
  repeater.mesh().sendFlood(repeater.advert("Col de la Croix", ADV_TYPE_REPEATER, 46.326, 7.124));
  run(4000);
  room.mesh().kind = ADV_TYPE_ROOM;
  room.mesh().sendFlood(room.advert("Refuge", ADV_TYPE_ROOM));
  run(9000);
  sensor.mesh().kind = ADV_TYPE_SENSOR;  // never announced
  tabNodes();
  check(shows("Last hour") && shows("Col de la Croix") && shows("Repeater · direct") && shows("Refuge") &&
            shows("Room server"),
        "mesh: every kind of device is listed");
  save("mesh-22-nodes");
  int before = refreshes;
  tap(270, kTabFoot);
  check(shows("Searching") && refreshes == before + 1, "mesh: search nearby");
  save("mesh-23-searching");
  run(15000);
  check(shows("answer") && shows("Sensor "), "mesh: a device without a name appears with its kind and key");
  save("mesh-24-found");
  check(!refreshesDuring(60000), "mesh: nodes, no refresh at rest");

  const auto openNode = [](const char *name) {
    tabNodes();
    const std::vector<Peer> all = peers();
    for (size_t i = 0; i < all.size(); i++)
      if (!strcmp(all[i].name, name)) return tap(200, 124 + 44 + 53 + 107 * static_cast<int>(i));
  };
  openNode("Col de la Croix");
  check(shows("46.32600, 7.12400") && shows("Turn on the GPS") && shows("Test the link") && !shows("Write"),
        "mesh: card of a repeater, position without a distance");
  gpsSim.status.fix.latitude = 45.924;
  gpsSim.status.fix.longitude = 6.869;
  gpsSim.status.fixAgeS = 20;
  tabNodes();
  back();
  openNode("Col de la Croix");
  check(shows("48.8 km north-east of you"), "mesh: distance and direction from our position");
  before = refreshes;
  const size_t sent = me().sentAt.size();
  tap(270, kFoot);
  check(shows("Waiting") && refreshes == before + 1, "mesh: link test started");
  run(10000);
  check(shows("Answered today") && shows("It hears you: good (8.5 dB)") && shows("You hear it"),
        "mesh: link test, both ways");
  check(me().sentAt.size() == sent + 1, "mesh: one packet for a test");
  save("mesh-25-tested");
  gpsShot("mesh-repeater");
  repeater.mesh().forward = false;
  tap(270, kFoot);
  run(20000);
  check(shows("No answer, today") && shows("out of reach"), "mesh: link test without an answer");
  gpsShot("mesh-silent");
  back();
  openNode("Refuge");
  tap(270, kFoot);
  run(20000);
  check(shows("Many room servers never answer"), "mesh: room server, the silence is explained");
  gpsShot("mesh-room");
  back();
  openNode("Alice");
  check(shows("Write") && shows("Person"), "mesh: card of a person");
  tap(270, kFoot);
  run(20000);
  check(shows("Most devices do not answer"), "mesh: person, the silence is explained");
  gpsShot("mesh-person");
  tap(270, 792);
  check(shows("Alice (") && shows("on part à huit"), "mesh: from the card to the conversation");
  back();
  check(shows("Test the link"), "mesh: and back to the card");
  back();

  tabStatus();
  check(shows("2 repeaters heard in the last hour, best -92 dBm: good reception"), "mesh: verdict in plain words");
  run(60000);
  tap(140, kTabFoot);
  run(8000);
  check(shows("sent today at 15:") && !shows("repeated by 2"), "mesh: announcement, only what was heard");
  save("mesh-26-status");
  repeater.mesh().forward = true;
  run(60000);
  tap(140, kTabFoot);
  run(10000);
  check(shows("repeated by 2"), "mesh: announcement repeated, proof that a repeater is near");
  gpsShot("mesh-status");

  // Tested through a repeater, then heard directly: the result must not pretend that it hears us.
  {
    Relay far;
    ether.hears = [](int from, int to) { return from + to != 7 || from * to; };  // everybody but us
    far.mesh().sendFlood(far.advert("Far", ADV_TYPE_REPEATER));
    run(8000);
    openNode("Far");
    tap(270, kFoot);
    run(20000);
    check(shows("through 1 repeater") && shows("Weakest hop there"), "mesh: link test through a repeater");
    ether.hears = [](int, int) { return true; };
    far.mesh().sendFlood(far.advert("Far", ADV_TYPE_REPEATER));
    run(8000);
    check(shows(", direct") && shows("Weakest hop there") && !shows("It hears you"),
          "mesh: heard directly since, the test still tells its own way");
    save("mesh-26b-way-changed");
    back();
  }
  tabMessages();
  openRow(0);
  gpsSim.status.fixAgeS = UINT32_MAX;
}

void testLater(Device &alice) {
  back();
  // Two hours, then two days later.
  ether.epoch += 2 * 3600;
  tabNodes();
  check(shows("Last 24 hours") && !shows("Last hour"), "mesh: groups follow the time");
  ether.epoch += 2 * 24 * 3600;
  alice.node.announce();
  run(8000);
  tabNodes();
  check(shows("Last hour") && shows("Older") && shows("25 Dec"), "mesh: old devices keep their date");
  save("mesh-27-older");
  // The most that the status can say.
  setName(std::string(kNameSize - 1, 'W').c_str());
  setRegion(Region::France);
  tabStatus();
  gpsShot("mesh-status-longest");
  setTransmit(false);
  tabStatus();
  gpsShot("mesh-status-read-only");
  setTransmit(true);
  setRegion(Region::None);
  setName("béa");
  hal::setRadio(false);
  tabStatus();
  check(shows("The radio is off: nothing is received"), "mesh: status, radio off");
  save("mesh-28-radio-off");
  tabMessages();
  check(shows("The radio is off"), "mesh: list, radio off");
  hal::setRadio(true);
}

void testSilence(Device &alice) {
  tabStatus();
  tap(400, kTabFoot);
  option(1);
  check(shows("Transmission: off") && status().consent == Consent::Refused,
        "mesh: transmission turned off from the settings");
  back();
  tabNodes();
  tap(270, kTabFoot);
  check(shows("Enable transmission?"), "mesh: no search without consent");
  tap(270, kFoot);
  tabMessages();
  const size_t sent = me().sentAt.size();
  const char *name = conversationNamed(alice.node, "béa") ? "béa" : alice.node.conversations()[0].name;
  alice.node.send(conversationNamed(alice.node, name), "Toujours là ?");
  run(60000);
  check(shows("Toujours là ?") && me().sentAt.size() == sent,
        "mesh: transmission off, message read, no acknowledgement");

  // Dozens of contacts.
  for (int i = 0; i < 20; i++) {
    Device neighbor(("Voisin " + std::to_string(i)).c_str());
    neighbor.node.announce();
    ether.run(3000);
  }
  run(3000);
  int before = refreshes;
  tap(kScroll, kListDown);
  check(shows("Voisin") && refreshes == before + 1, "mesh: next page of conversations");
  for (int i = 0; i < 6; i++) tap(kScroll, kListDown);
  save("mesh-29-end-of-list");
  before = refreshes;
  tap(kScroll, kListDown);
  check(refreshes == before, "mesh: at the end, the arrow does nothing");
  for (int i = 0; i < 6; i++) tap(kScroll, kListUp);
  check(shows("Public"), "mesh: back to the top of the list");
  tabNodes();
  before = refreshes;
  tap(kScroll, kNodesDown);
  check(refreshes == before + 1, "mesh: next page of devices");
  save("mesh-30-nodes-page");
  tap(kScroll, kNodesUp);
  check(shows("Last hour"), "mesh: previous page of devices");
}

void testLeaks() {
  home();
  check(shows("Reader"), "mesh: back to the home screen");
  const auto cycle = [] {
    openMesh();
    openRow(0);
    tap(440, 130);
    tap(270, kFoot);
    back();
    tabNodes();
    tap(200, 221);
    back();
    tabStatus();
    tap(400, kTabFoot);
    option(0);  // keyboard open, then home button
    home();
  };
  cycle();
  cycle();
  const long blocks = liveBlocks;
  for (int i = 0; i < 100; i++) cycle();
  check(liveBlocks == blocks, "mesh: no block lost after 100 openings/closings, keyboard included");
}

void testApp() {
  setenv("TZ", rtc::kTimezone, 1);
  tzset();
  simulatedTime = true;
  const uint32_t epoch = ether.epoch;
  ether.epoch = 1798207500 - ether.now / 1000;  // December 25, 2026 at 15:05
  ether.hears = [](int, int) { return true; };
  {
    Device alice("Alice"), hugo("Hugo Lefèvre"), camille("Camille");
    testMessages(alice, hugo, camille);
    testDrafts();
    testAsleep(hugo);
    testReading(hugo, camille);
    testForget(hugo);
    testNodes();
    testLater(alice);
    testSilence(alice);
    testLeaks();
  }
  ether.epoch = epoch;
  simulatedTime = false;
}

}  // namespace

void testMesh() {
  testMeshProtocol();
  testKeyboard();
  testApp();
}
