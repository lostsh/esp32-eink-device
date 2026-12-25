// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mesh_sim.h"

#include <lvgl.h>
#include <string.h>

#include <algorithm>

#include "mesh/service.h"

Ether ether;

static uint32_t wall() { return ether.epoch ? ether.epoch + ether.now / 1000 : 0; }

void Ether::run(uint32_t ms) {
  const uint32_t end = now + ms;
  for (Station *s : stations) s->wakeAt = 0;  // a command may have been issued since
  for (;;) {
    for (Station *s : stations) {
      const bool sent = s->sendingUntil && now >= s->sendingUntil;
      if (sent && !s->outgoing.empty()) {
        broadcast(s, s->outgoing);
        s->outgoing.clear();
      }
    }
    for (Station *s : stations) {
      const bool interrupted = !s->inbox.empty() || (s->sendingUntil && now >= s->sendingUntil);
      if (!interrupted && now < s->wakeAt) continue;
      s->loop();
      const uint32_t wait = s->waitMs();
      s->wakeAt = wait > UINT32_MAX - now ? UINT32_MAX : now + wait;
    }
    if (now >= end) return;
    now++;
  }
}

void Ether::broadcast(const Station *from, const std::string &packet) {
  const uint32_t start = from->sentAt.back().first;
  for (Station *to : stations) {
    if (!audible(from, to)) continue;
    bool lost = to->sendingUntil;
    for (const Station *other : stations)  // collision: two transmissions overlap at the receiver
      if (other != from && !other->sentAt.empty() && (other == to || audible(other, to)))
        lost |= other->sentAt.back().first + other->sentAt.back().second > start;
    if (!lost) to->inbox.push(packet);
  }
}

int Ether::indexOf(const Station *station) const {
  return std::find(stations.begin(), stations.end(), station) - stations.begin();
}

Station::Station() { ether.stations.push_back(this); }
Station::~Station() { ether.stations.erase(std::find(ether.stations.begin(), ether.stations.end(), this)); }

void Station::random(uint8_t *out, size_t size) {
  static uint32_t state = 12345;  // fixed sequence: the tests are reproducible
  for (size_t i = 0; i < size; i++) out[i] = (state = state * 1664525 + 1013904223) >> 24;
}

int Station::recvRaw(uint8_t *bytes, int size) {
  if (inbox.empty()) return 0;
  const std::string packet = inbox.front();
  inbox.pop();
  const int n = std::min<int>(size, packet.size());
  memcpy(bytes, packet.data(), n);
  return n;
}

bool Station::startSendRaw(const uint8_t *bytes, int length) {
  const uint32_t ms = messaging::airtimeMs(length);
  sentAt.push_back({ether.now, ms});
  sendingUntil = ether.now + ms;
  outgoing.assign(reinterpret_cast<const char *>(bytes), length);
  ether.transmissions++;
  return true;
}

bool Station::isReceiving() {
  for (Station *s : ether.stations)
    if (s->sendingUntil && ether.audible(s, this)) return true;
  return false;
}

Device::Device(const char *name, bool transmit) : node(*this, *this, *this, wall) {
  node.createIdentity(*this);
  if (*name) node.setName(name);
  if (transmit) node.setTransmit(true);
  node.begin();
}

Relay::Relay()
    : gate_(*this, *this), pool_(gate_), clock_(wall, *this), mesh_(gate_, *this, *this, clock_, pool_, seen_) {
  gate_.allowed = true;
  mesh_.self_id = mesh::LocalIdentity(this);
  mesh_.begin();
}

messaging::Id conversationNamed(messaging::Node &node, const char *name) {
  for (const messaging::Conversation &c : node.conversations())
    if (!strcmp(c.name, name)) return c.id;
  return 0;
}

Device &me() {
  static Device device("", false);
  return device;
}

// --- service.h ------------------------------------------------------------------

namespace messaging {

void begin() {}
void update() {}
void flush() {}

// The interface's time drives the radio's.
static Node &node() {
  static uint32_t last = lv_tick_get();
  const uint32_t elapsed = lv_tick_elaps(last);
  last = lv_tick_get();
  me();
  if (elapsed) ether.run(elapsed);
  return me().node;
}

uint32_t revision() { return node().revision(); }
int unread() { return node().unread(); }
Status status() { return node().status(); }
std::vector<Conversation> conversations() { return node().conversations(); }
std::vector<Message> messages(Id conversation) { return node().messages(conversation); }
void markRead(Id conversation) { node().markRead(conversation); }
size_t maxText(Id conversation) { return node().maxText(conversation); }

Result send(Id conversation, const char *text) { return node().send(conversation, text); }
Result retry(uint32_t message) { return node().retry(message); }
Result announce() { return node().announce(); }
Result joinChannel(const char *name) { return node().joinChannel(name); }
void forget(Id conversation) { node().forget(conversation); }
bool setName(const char *name) { return node().setName(name); }
void setTransmit(bool allowed) { node().setTransmit(allowed); }
void setPower(int dbm) { node().setPower(dbm); }

}  // namespace messaging
