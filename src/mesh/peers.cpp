// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Everything heard around: devices, repeaters that pass our packets on, link tests. And the drafts.
#include <string.h>

#include <algorithm>

#include "node.h"
#include "seal.h"
#include "text.h"

namespace messaging {

static constexpr uint32_t kProbeQueueMs = 60 * 1000;
static constexpr uint32_t kSearchMs = 9000;  // a repeater waits up to 5.5 s before it answers
// One packet makes many devices transmit. And a repeater only answers four searches in two minutes.
static constexpr uint32_t kAskPeriodMs = 30 * 1000;
static constexpr int kMaxTestHops = 8;
static constexpr uint8_t kDiscover = 0x80, kDiscovered = 0x90;  // MeshCore control packets
static constexpr uint8_t kGetTelemetry = 3;
static constexpr int kDiscoverSize = 6, kTelemetrySize = 9;
static constexpr uint32_t kPeersKind = 0x3150534D, kDraftsKind = 0x3144534D;

static_assert(static_cast<int>(Kind::Person) == ADV_TYPE_CHAT &&
                  static_cast<int>(Kind::Repeater) == ADV_TYPE_REPEATER &&
                  static_cast<int>(Kind::Room) == ADV_TYPE_ROOM && static_cast<int>(Kind::Sensor) == ADV_TYPE_SENSOR,
              "Kind is written in the files with the values of MeshCore");

static int hopsOf(uint8_t pathLength) { return pathLength & 63; }
static int bytesOf(uint8_t pathLength) { return hopsOf(pathLength) * ((pathLength >> 6) + 1); }
static int8_t dBm(float value) { return std::min(std::max(value, -127.f), 0.f); }
static int8_t quarters(float snr) { return std::min(std::max(snr * 4, -127.f), 127.f); }

// --- Devices ------------------------------------------------------------------

Node::Heard *Node::findPeer(Id id) {
  for (int i = 0; i < peerCount_; i++)
    if (!memcmp(peers_[i].key, &id, sizeof id)) return &peers_[i];
  return nullptr;
}

// Moves the device to the top of the list, added if needed.
Node::Heard &Node::hear(const uint8_t *key, uint8_t kind) {
  int index = 0;
  while (index < peerCount_ && memcmp(peers_[index].key, key, PUB_KEY_SIZE)) index++;
  Heard peer = {};
  if (index < peerCount_) {
    peer = peers_[index];
  } else {
    memcpy(peer.key, key, sizeof peer.key);
    peer.kind = kind;
    peer.pathLength = kNoPath;
    peer.snrThere = peer.snrBack = kNoSnr;
    if (peerCount_ < kPeers) {
      peerCount_++;
    } else {
      // The most numerous kind loses its oldest device: false people do not erase the repeaters.
      int counts[16] = {};
      for (const Heard &p : peers_) counts[p.kind & 15]++;
      const int crowd = std::max_element(counts, counts + 16) - counts;
      for (index = kPeers - 1; (peers_[index].kind & 15) != crowd;) index--;
    }
  }
  memmove(&peers_[1], &peers_[0], index * sizeof(Heard));
  peers_[0] = peer;
  peers_[0].at = clock_.wall();
  peersDirty = true;
  revision_++;
  return peers_[0];
}

// The packet being processed came this way.
void Node::measure(Heard &peer, uint8_t pathLength, const uint8_t *path) {
  peer.rssi = dBm(gate_.getLastRSSI());
  peer.snr = quarters(gate_.getLastSNR());
  peer.pathLength = pathLength;
  memset(peer.path, 0, sizeof peer.path);
  const int bytes = bytesOf(pathLength);
  if (bytes && bytes <= kKeptPath) memcpy(peer.path, path, bytes);
}

void Node::onDiscoveredContact(ContactInfo &contact, bool, uint8_t pathLength, const uint8_t *path) {
  if (contact.type == ADV_TYPE_NONE) return;
  const Heard *known = findPeer(idOf(contact));
  // An old announcement sent again by someone else proves nothing. MeshCore only checks the contacts.
  if (known && contact.last_advert_timestamp <= known->announcedAt && !findContact(idOf(contact))) return;
  Heard &peer = hear(contact.id.pub_key, contact.type);
  peer.kind = contact.type <= ADV_TYPE_SENSOR ? contact.type : 0;
  peer.announcedAt = contact.last_advert_timestamp;
  clean(peer.name, sizeof peer.name, contact.name);
  peer.latitude = contact.gps_lat;
  peer.longitude = contact.gps_lon;
  measure(peer, pathLength, path);
  // Room servers and sensors may repeat too, but not all do: they are only counted when they are heard doing it.
  if (!hopsOf(pathLength) && peer.kind == ADV_TYPE_REPEATER) onRelay(peer.key, 3);
  if (findContact(idOf(contact))) contactsDirty = true;
}

std::vector<Peer> Node::peers() {
  std::vector<Peer> out;
  out.reserve(peerCount_);
  const auto snr = [](int8_t value) { return value == kNoSnr ? kUnknownSnr : value / 4.f; };
  for (int i = 0; i < peerCount_; i++) {
    const Heard &h = peers_[i];
    Peer p = {};
    memcpy(&p.id, h.key, sizeof p.id);
    p.kind = static_cast<Kind>(h.kind);
    mesh::Utils::toHex(p.key, h.key, 8);
    memcpy(p.name, h.name, sizeof p.name);
    p.at = h.at;
    p.hops = h.pathLength == kNoPath ? -1 : hopsOf(h.pathLength);
    p.rssi = h.rssi;
    p.snr = h.snr / 4.f;
    p.hasPosition = (h.latitude || h.longitude) && h.latitude >= -90000000 && h.latitude <= 90000000 &&
                    h.longitude >= -180000000 && h.longitude <= 180000000;
    p.latitude = h.latitude / 1e6;
    p.longitude = h.longitude / 1e6;
    p.testedAt = h.testedAt;
    p.testHops = h.testHops;
    p.snrThere = snr(h.snrThere);
    p.snrBack = snr(h.snrBack);
    out.push_back(p);
  }
  return out;
}

Result Node::addContact(Id id) {
  if (findContact(id)) return Result::Ok;
  const Heard *peer = findPeer(id);
  if (!peer || peer->kind != ADV_TYPE_CHAT) return Result::Unknown;
  ContactInfo c = {};
  memcpy(c.id.pub_key, peer->key, sizeof peer->key);
  memcpy(c.name, peer->name, sizeof c.name);
  c.type = ADV_TYPE_CHAT;
  c.out_path_len = OUT_PATH_UNKNOWN;
  c.last_advert_timestamp = peer->announcedAt;
  c.lastmod = clock_.getCurrentTime();
  c.gps_lat = peer->latitude;
  c.gps_lon = peer->longitude;
  if (!BaseChatMesh::addContact(c)) return Result::Full;
  contactsDirty = true;
  revision_++;
  return Result::Ok;
}

std::string Node::savePeers() const {
  return seal(kPeersKind, std::string(reinterpret_cast<const char *>(peers_), peerCount_ * sizeof(Heard)));
}

bool Node::loadPeers(const std::string &data) {
  const char *body;
  size_t size;
  const bool ok = unseal(kPeersKind, data, &body, &size) && size % sizeof(Heard) == 0 && size <= sizeof peers_;
  if (ok) {
    memcpy(peers_, body, size);
    peerCount_ = size / sizeof(Heard);
    for (int i = 0; i < peerCount_; i++) {
      peers_[i].name[kNameSize - 1] = 0;
      if (!mesh::Packet::isValidPathLen(peers_[i].pathLength)) peers_[i].pathLength = kNoPath;
    }
    return true;
  }
  // First start of this version: what is known of the contacts.
  std::vector<ContactInfo> contacts;
  contacts.reserve(getNumContacts());
  ContactInfo c;
  for (ContactsIterator it = startContactsIterator(); it.hasNext(this, c);) contacts.push_back(c);
  std::stable_sort(contacts.begin(), contacts.end(),
                   [](const ContactInfo &a, const ContactInfo &b) { return a.lastmod < b.lastmod; });
  for (const ContactInfo &contact : contacts) {
    Heard &peer = hear(contact.id.pub_key, contact.type <= ADV_TYPE_SENSOR ? contact.type : 0);
    peer.announcedAt = contact.last_advert_timestamp;
    peer.at = contact.lastmod;
    clean(peer.name, sizeof peer.name, contact.name);
  }
  return false;
}

// --- Repeaters ----------------------------------------------------------------

// `key`: 1 to 3 first bytes, all that a packet tells. Two repeaters may share one byte: counted once.
void Node::onRelay(const uint8_t *key, int size) {
  const uint32_t now = millis_.getMillis();
  Relay *slot = &relays_[0];
  for (Relay &r : relays_) {
    if (r.size && !memcmp(r.key, key, std::min<int>(r.size, size))) {
      slot = &r;
      break;
    }
    if (slot->size && (!r.size || now - r.at > now - slot->at)) slot = &r;
  }
  if (slot->size < size || memcmp(slot->key, key, size)) {
    memcpy(slot->key, key, size);
    slot->size = size;
  }
  slot->at = now;
  slot->rssi = dBm(gate_.getLastRSSI());
  slot->snr = quarters(gate_.getLastSNR());
}

void Node::watch(const mesh::Packet *packet, uint32_t message) {
  Echo &echo = echoes_[nextEcho_];
  nextEcho_ = (nextEcho_ + 1) % kEchoes;
  echo = {};
  packet->calculatePacketHash(echo.hash);
  echo.type = packet->getPayloadType();
  echo.message = message;
}

// Our own packet heard again: a repeater is near, and it hears us.
void Node::listenForEcho(const mesh::Packet *packet) {
  const int hops = packet->getPathHashCount();
  if (packet->isRouteFlood() && !hops) return;
  const uint8_t by = packet->isRouteFlood() ? packet->path[(hops - 1) * packet->getPathHashSize()] : 0;
  uint8_t hash[MAX_HASH_SIZE];
  bool hashed = false;
  for (Echo &echo : echoes_) {
    if (!echo.type || echo.type != packet->getPayloadType() || echo.count == sizeof echo.by) continue;
    if (!hashed) packet->calculatePacketHash(hash);
    hashed = true;
    if (memcmp(hash, echo.hash, sizeof hash) || memchr(echo.by, by, echo.count)) continue;
    echo.by[echo.count++] = by;
    if (!echo.message) {
      announcementRepeats_ = std::max(announcementRepeats_, echo.count);
      revision_++;
    } else if (Record *record = findRecord(echo.message)) {
      record->radio = kAired | std::max<uint8_t>(record->radio & ~kAired, echo.count);
      historyChanged();
    }
  }
}

void Node::logRxRaw(float, float, const uint8_t *, int) {
  heard_ = true;
  heardAt_ = clock_.wall();
  heardMs_ = millis_.getMillis();
}

Reception Node::reception() {
  Reception r = {};
  const uint32_t now = millis_.getMillis();
  r.heard = heard_;
  r.heardLately = heard_ && now - heardMs_ < kHourMs;
  r.at = heardAt_;
  for (const Relay &relay : relays_) {
    if (!relay.size || now - relay.at >= kHourMs) continue;
    if (!r.repeaters++ || relay.rssi > r.rssi) {
      r.rssi = relay.rssi;
      r.snr = relay.snr / 4.f;
    }
  }
  r.noise = gate_.getNoiseFloor();
  r.announced = announced_;
  r.announcement = announcement_;
  r.announcedAt = announcementAt_;
  r.repeats = announcementRepeats_;
  return r;
}

// --- Link test ----------------------------------------------------------------

// There and back along the way of its last announcement. A trace is the only packet that every repeater passes on
// without a login; each station adds the signal quality with which it heard the previous one.
// Returns the number of stations, 0 if the way is unknown or too long.
int Node::tracePath(const Heard &peer, uint8_t *out, uint8_t *flags) const {
  const int hops = peer.pathLength == kNoPath ? 0 : hopsOf(peer.pathLength);
  if (hops > kMaxTestHops || (hops && bytesOf(peer.pathLength) > kKeptPath)) return 0;
  // Sizes possible in a trace: 1, 2 or 4 bytes.
  const int kept = (peer.pathLength >> 6) + 1, size = !hops ? 4 : kept == 1 ? 1 : 2;
  *flags = size / 2;
  const int entries = 2 * hops + 1;
  for (int i = 0; i < entries; i++) {
    const int back = i < hops ? hops - 1 - i : i - hops - 1;
    memcpy(out + i * size, i == hops ? peer.key : peer.path + back * kept, size);
  }
  return entries;
}

uint32_t Node::testCost(Id id) {
  if (!id) return airtimeMs(2 + kDiscoverSize);
  const Heard *peer = findPeer(id);
  if (!peer || !peer->kind) return 0;
  if (peer->kind == ADV_TYPE_CHAT)
    return airtimeMs(2 + (settings_.region == Region::None ? 0 : 4) + 2 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE);
  uint8_t path[MAX_PATH_SIZE], flags;
  const int entries = tracePath(*peer, path, &flags);
  return entries ? airtimeMs(2 + 9 + (entries << flags)) : 0;
}

Result Node::startProbe(Id peer) {
  probe_.test.state = Test::Queued;
  probe_.test.peer = peer;
  probe_.deadline = futureMillis(kProbeQueueMs);
  revision_++;
  return Result::Ok;
}

bool Node::tooSoon(Ask &last) {
  const uint32_t now = millis_.getMillis();
  if (last.done && now - last.at < kAskPeriodMs) return true;
  last = {true, now};
  return false;
}

void Node::endProbe(Test::State state) {
  probe_.test.state = state;
  revision_++;
}

Result Node::testLink(Id id) {
  Result result = ready();
  if (result != Result::Ok) return result;
  if (probe_.active()) return Result::Busy;
  const Heard *peer = findPeer(id);
  if (!testCost(id) || !peer) return Result::Unknown;
  if (peer->kind == ADV_TYPE_CHAT && tooSoon(personTest_)) return Result::TooSoon;
  probe_ = Probe();
  if (peer->kind == ADV_TYPE_CHAT) {
    // Same as the "path discovery" of the MeshCore app: a telemetry request, sent through all the repeaters. The
    // device only answers if its owner allowed it.
    if ((result = addContact(id)) != Result::Ok) return result;
    ContactInfo *contact = findContact(id);
    uint8_t request[kTelemetrySize] = {kGetTelemetry, 0xFE};  // the battery only
    getRNG()->random(&request[5], 4);
    const uint8_t length = contact->out_path_len;
    contact->out_path_len = OUT_PATH_UNKNOWN;
    const int how = sendRequest(*contact, request, sizeof request, probe_.tag, probe_.wait);
    contact->out_path_len = length;
    return how == MSG_SEND_FAILED ? Result::Full : startProbe(id);
  }
  uint8_t path[MAX_PATH_SIZE], flags;
  probe_.entries = tracePath(*peer, path, &flags);
  getRNG()->random(reinterpret_cast<uint8_t *>(&probe_.tag), sizeof probe_.tag);
  getRNG()->random(reinterpret_cast<uint8_t *>(&probe_.code), sizeof probe_.code);
  probe_.wait = calcDirectTimeoutMillisFor(testCost(id), probe_.entries);
  mesh::Packet *packet = createTrace(probe_.tag, probe_.code, flags);
  if (!packet) return Result::Full;
  sendDirect(packet, path, probe_.entries << flags);
  return startProbe(id);
}

Result Node::search() {
  const Result result = ready();
  if (result != Result::Ok) return result;
  if (probe_.active()) return Result::Busy;
  if (tooSoon(search_)) return Result::TooSoon;
  probe_ = Probe();
  probe_.wait = kSearchMs;
  getRNG()->random(reinterpret_cast<uint8_t *>(&probe_.tag), sizeof probe_.tag);
  uint8_t request[kDiscoverSize] = {kDiscover, 1 << ADV_TYPE_REPEATER | 1 << ADV_TYPE_ROOM | 1 << ADV_TYPE_SENSOR};
  memcpy(&request[2], &probe_.tag, 4);
  mesh::Packet *packet = createControlData(request, sizeof request);
  if (!packet) return Result::Full;
  sendZeroHop(packet);
  return startProbe(0);
}

void Node::onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t code, uint8_t, const uint8_t *snrs, const uint8_t *,
                       uint8_t) {
  if (tag != probe_.tag || code != probe_.code || packet->path_len != probe_.entries) return;
  const Heard *known = findPeer(probe_.test.peer);
  if (!known) return endProbe(Test::Silent);
  Heard &peer = hear(known->key, known->kind);
  const int hops = probe_.entries / 2;
  peer.snrThere = peer.snrBack = INT8_MAX;
  for (int i = 0; i < probe_.entries; i++) {
    int8_t &weakest = i <= hops ? peer.snrThere : peer.snrBack;
    weakest = std::min(weakest, std::max<int8_t>(snrs[i], kNoSnr + 1));
  }
  peer.snrBack = std::min(peer.snrBack, quarters(packet->getSNR()));
  peer.testedAt = peer.at;
  peer.testHops = hops;
  peer.rssi = dBm(gate_.getLastRSSI());
  peer.snr = quarters(packet->getSNR());
  if (!hops) {
    peer.pathLength = 0;
    onRelay(peer.key, 3);
  }
  endProbe(Test::Answered);
}

void Node::onControlDataRecv(mesh::Packet *packet) {
  const uint8_t *data = packet->payload, *key = data + 6;
  const uint8_t kind = data[0] & 15;
  if ((data[0] & 0xF0) != kDiscovered || packet->payload_len < 6 + PUB_KEY_SIZE ||
      memcmp(&data[2], &probe_.tag, 4) != 0 || kind < ADV_TYPE_REPEATER || kind > ADV_TYPE_SENSOR ||
      self_id.matches(key))
    return;
  Id id;
  memcpy(&id, key, sizeof id);
  Test &test = probe_.test;
  if (test.found == kFound || std::find(probe_.found, probe_.found + test.found, id) != probe_.found + test.found)
    return;
  probe_.found[test.found++] = id;
  // Not signed: the name and the kind of a known device stay.
  Heard &peer = hear(key, kind);
  measure(peer, 0, nullptr);
  peer.snrThere = std::max<int8_t>(data[1], kNoSnr + 1);
  peer.snrBack = peer.snr;
  peer.testedAt = peer.at;
  peer.testHops = 0;
  if (peer.kind == ADV_TYPE_REPEATER) onRelay(peer.key, 3);
}

bool Node::onContactPathRecv(ContactInfo &from, uint8_t *in, uint8_t inLength, uint8_t *out, uint8_t outLength,
                             uint8_t extraType, uint8_t *extra, uint8_t extraLength) {
  const bool reciprocal =
      BaseChatMesh::onContactPathRecv(from, in, inLength, out, outLength, extraType, extra, extraLength);
  if (extraType != PAYLOAD_TYPE_RESPONSE || extraLength < 4 || probe_.test.state != Test::Waiting ||
      probe_.test.peer != idOf(from) || memcmp(extra, &probe_.tag, 4) != 0)
    return reciprocal;
  Heard &peer = hear(from.id.pub_key, from.type);
  measure(peer, inLength, in);
  peer.snrThere = kNoSnr;  // it does not tell
  peer.snrBack = peer.snr;
  peer.testedAt = peer.at;
  peer.testHops = hopsOf(inLength);
  endProbe(Test::Answered);
  return false;  // no need to transmit again
}

// --- Drafts -------------------------------------------------------------------

std::string Node::draft(Id conversation) const {
  for (int i = 0; i < draftCount_; i++)
    if (drafts_[i].conversation == conversation) return drafts_[i].text;
  return "";
}

void Node::dropDraft(Id conversation) {
  for (int i = 0; i < draftCount_; i++) {
    if (drafts_[i].conversation != conversation) continue;
    memmove(&drafts_[i], &drafts_[i + 1], (--draftCount_ - i) * sizeof(Draft));
    draftsDirty = true;
    revision_++;
    return;
  }
}

void Node::setDraft(Id conversation, const std::string &text) {
  if (text == draft(conversation) || text.size() >= kTextSize) return;
  dropDraft(conversation);
  if (text.empty()) return;
  if (draftCount_ == kDrafts) dropDraft(drafts_[0].conversation);
  Draft &d = drafts_[draftCount_++];
  d = {};
  d.conversation = conversation;
  memcpy(d.text, text.c_str(), text.size());
  draftsDirty = true;
  revision_++;
}

std::string Node::saveDrafts() const {
  return seal(kDraftsKind, std::string(reinterpret_cast<const char *>(drafts_), draftCount_ * sizeof(Draft)));
}

bool Node::loadDrafts(const std::string &data) {
  const char *body;
  size_t size;
  if (!unseal(kDraftsKind, data, &body, &size) || size % sizeof(Draft) || size > sizeof drafts_) return false;
  memcpy(drafts_, body, size);
  draftCount_ = size / sizeof(Draft);
  for (Draft &d : drafts_) d.text[kTextSize - 1] = 0;
  return true;
}

}  // namespace messaging
