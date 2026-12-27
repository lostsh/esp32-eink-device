// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mesh_sim.h"

#include "hal/hal.h"

#include <SHA256.h>
#include <time.h>
#include <lvgl.h>
#include <string.h>

#include <algorithm>

#include "mesh/service.h"

Ether ether;

static uint32_t wall() { return ether.epoch ? ether.epoch + ether.now / 1000 : 0; }

// millis() starts again from 0 after 49 days.
static bool reached(uint32_t time) { return static_cast<int32_t>(ether.now - time) >= 0; }

void Ether::run(uint32_t ms) {
  const uint32_t end = now + ms;
  if (epoch && end < now) epoch += UINT32_MAX / 1000;
  for (Station *s : stations) s->wakeAt = now;  // a command may have been issued since
  for (;;) {
    for (Station *s : stations) {
      const bool sent = s->sendingUntil && reached(s->sendingUntil);
      if (sent && !s->outgoing.empty()) {
        broadcast(s, s->outgoing);
        s->outgoing.clear();
      }
    }
    for (Station *s : stations) {
      const bool interrupted = !s->inbox.empty() || (s->sendingUntil && reached(s->sendingUntil));
      if (!interrupted && !reached(s->wakeAt)) continue;
      s->loop();
      s->wakeAt = now + std::min<uint32_t>(s->waitMs(), INT32_MAX);
    }
    if (reached(end)) return;
    uint32_t wait = end - now;  // until something happens
    for (const Station *s : stations) {
      if (!s->inbox.empty()) wait = 1;
      if (s->sendingUntil) wait = std::min<uint32_t>(wait, std::max(1, static_cast<int>(s->sendingUntil - now)));
      wait = std::min<uint32_t>(wait, std::max(1, static_cast<int>(s->wakeAt - now)));
    }
    now += wait;
  }
}

void Ether::broadcast(const Station *from, const std::string &packet) {
  const uint32_t start = from->sentAt.back().first;
  for (Station *to : stations) {
    if (!audible(from, to)) continue;
    bool lost = to->sendingUntil;
    for (const Station *other : stations)  // collision: two transmissions overlap at the receiver
      if (other != from && !other->sentAt.empty() && (other == to || audible(other, to)))
        lost |= other->sendingUntil || now - (other->sentAt.back().first + other->sentAt.back().second) < now - start;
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
  lastSent = outgoing = std::string(reinterpret_cast<const char *>(bytes), length);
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

// Same rules as MeshCore's repeater: hops allowed without a region, regions known.
bool Relay::Mesh::allowPacketForward(const mesh::Packet *packet) {
  if (!forward || packet->isMarkedDoNotRetransmit()) return false;
  if (packet->getRouteType() == ROUTE_TYPE_FLOOD) return packet->getPathHashCount() < unscopedHops;
  if (packet->getRouteType() != ROUTE_TYPE_TRANSPORT_FLOOD) return true;
  return knowsFrance && packet->transport_codes[0] == frenchCode(packet);
}

uint16_t frenchCode(const mesh::Packet *packet) {
  static constexpr uint8_t kKey[16] = {0xe3, 0x1f, 0x97, 0xb9, 0x8d, 0x8a, 0xc1, 0x06,
                                       0x49, 0xb6, 0x82, 0x2b, 0xf9, 0x6d, 0x9b, 0x09};
  const uint8_t type = packet->getPayloadType();
  uint16_t code;
  SHA256 sha;
  sha.resetHMAC(kKey, sizeof kKey);
  sha.update(&type, 1);
  sha.update(packet->payload, packet->payload_len);
  sha.finalizeHMAC(kKey, sizeof kKey, &code, sizeof code);
  return code == 0 ? 1 : code == 0xFFFF ? 0xFFFE : code;
}

mesh::Packet *Relay::advert(const char *name, uint8_t type, double latitude, double longitude) {
  uint8_t data[MAX_ADVERT_DATA_SIZE];
  AdvertDataBuilder plain(type, name), placed(type, name, latitude, longitude);
  return mesh_.createAdvert(mesh_.self_id, data, (latitude ? placed : plain).encodeTo(data));
}

// Same answer as MeshCore's repeater and sensor.
void Relay::Mesh::onControlDataRecv(mesh::Packet *packet) {
  if ((packet->payload[0] & 0xF0) != 0x80 || !(packet->payload[1] & 1 << kind) || !forward) return;
  uint8_t data[6 + PUB_KEY_SIZE] = {static_cast<uint8_t>(0x90 | kind), static_cast<uint8_t>(packet->_snr)};
  memcpy(&data[2], &packet->payload[2], 4);
  memcpy(&data[6], self_id.pub_key, PUB_KEY_SIZE);
  sendZeroHop(createControlData(data, sizeof data), getRNG()->nextInt(0, 5000));
}

int Relay::Mesh::searchPeersByHash(const uint8_t *hash) { return friendKey && friendKey->isHashMatch(hash); }

void Relay::Mesh::getPeerSharedSecret(uint8_t *secret, int) { self_id.calcSharedSecret(secret, *friendKey); }

// Same answer as MeshCore's companion to a telemetry request.
void Relay::Mesh::onPeerDataRecv(mesh::Packet *packet, uint8_t type, int, const uint8_t *secret, uint8_t *data,
                                 size_t) {
  if (type != PAYLOAD_TYPE_REQ || data[4] != 3 || !packet->isRouteFlood()) return;
  uint8_t reply[8] = {};
  memcpy(reply, data, 4);
  sendFlood(
      createPathReturn(*friendKey, secret, packet->path, packet->path_len, PAYLOAD_TYPE_RESPONSE, reply, sizeof reply),
      300);
}

messaging::Id conversationNamed(messaging::Node &node, const char *name) {
  for (const messaging::Conversation &c : node.conversations())
    if (!strcmp(c.name, name)) return c.id;
  return 0;
}

// The apps read the system time: during a scenario, the clock of the radio replaces it.
bool simulatedTime = false;
extern "C" time_t time(time_t *out) noexcept {
  timespec real;
  clock_gettime(CLOCK_REALTIME, &real);
  const time_t t = simulatedTime ? static_cast<time_t>(ether.epoch + ether.now / 1000) : real.tv_sec;
  if (out) *out = t;
  return t;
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
Status status() {
  Status s = node().status();
  s.radio = hal::radioWanted();
  return s;
}
std::vector<Conversation> conversations() { return node().conversations(); }
std::vector<Message> messages(Id conversation) { return node().messages(conversation); }
void markRead(Id conversation, uint32_t last) { node().markRead(conversation, last); }
std::string lastSender() { return node().lastSender(); }
std::string draft(Id conversation) { return node().draft(conversation); }
void setDraft(Id conversation, const std::string &text) { node().setDraft(conversation, text); }
std::vector<Peer> peers() { return node().peers(); }
Reception reception() { return node().reception(); }
Test test() { return node().test(); }
uint32_t testCost(Id peer) { return node().testCost(peer); }
Result testLink(Id peer) { return node().testLink(peer); }
Result search() { return node().search(); }
Result addContact(Id peer) { return node().addContact(peer); }
size_t maxText(Id conversation) { return node().maxText(conversation); }

Result send(Id conversation, const char *text) { return node().send(conversation, text); }
Result retry(uint32_t message) { return node().retry(message); }
Result announce() { return node().announce(); }
Result joinChannel(const char *name) { return node().joinChannel(name); }
void forget(Id conversation) { node().forget(conversation); }
bool setName(const char *name) { return node().setName(name); }
void setTransmit(bool allowed) { node().setTransmit(allowed); }
void setPower(int dbm) { node().setPower(dbm); }
void setRegion(Region region) { node().setRegion(region); }

}  // namespace messaging
