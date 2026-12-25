// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "node.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "text.h"

namespace messaging {

static constexpr uint32_t kQueueTimeoutMs = 60 * 1000;       // channel busy or radio silent
static constexpr uint32_t kAnnouncePeriodMs = 60 * 1000;     // an announcement is relayed by the whole network
static constexpr uint32_t kFirstPlausibleTime = 1767225600;  // January 1, 2026
static constexpr uint8_t kFavourite = 1;                     // MeshCore flag: never replaced when the list is full

static constexpr char kPublicName[] = "Public";
static constexpr uint8_t kPublicKey[16] = {0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
                                           0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72};

uint32_t Clock::wall() const {
  const uint32_t now = wall_();
  return now >= kFirstPlausibleTime ? now : 0;
}

uint32_t Clock::getCurrentTime() {
  const uint32_t now = wall();
  return now ? now : floor_ + static_cast<uint32_t>(millis_.getMillis() / 1000);
}

Node::Node(mesh::Radio &radio, mesh::MillisecondClock &millis, mesh::RNG &rng, uint32_t (*wall)())
    : BaseChatMesh(gate_, millis, rng, clock_, pool_, seen_),
      millis_(millis),
      gate_(radio, millis),
      pool_(gate_),
      clock_(wall, millis) {
  setChannelKey(0, kPublicName, kPublicKey);
}

void Node::begin() {
  if (!settings_.name[0]) {
    snprintf(settings_.name, sizeof settings_.name, "T5-%02X%02X", self_id.pub_key[0], self_id.pub_key[1]);
  }
  gate_.allowed = settings_.consent == Consent::Granted;
  BaseChatMesh::begin();
}

// --- Loop and sending ---------------------------------------------------------

void Node::loop() {
  BaseChatMesh::loop();
  if (flight_.active && millisHasNowPassed(flight_.deadline)) {
    if (flight_.onAir) {
      attemptFailed();
    } else {
      pool_.dropOutbound();
      finish(State::Failed);
    }
  }
  if (!flight_.active) startNext();
}

bool Node::busy() {
  if (gate_.sending() || pool_.getOutboundTotal() || flight_.active) return true;
  for (int i = 0; i < historyCount_; i++)
    if (history_[i].state == State::Pending) return true;
  return false;
}

uint32_t Node::waitMs() {
  if (gate_.sending()) return 100;  // the end-of-transmission interrupt wakes it earlier
  const uint32_t now = millis_.getMillis();
  uint32_t wait = std::max<uint32_t>(pool_.nextDue(now), 20);  // due but channel busy: try again
  if (flight_.active) {
    const long left = static_cast<long>(flight_.deadline - now);
    wait = std::min<uint32_t>(wait, left > 0 ? left + 1 : 0);
  } else if (busy()) {
    wait = std::min<uint32_t>(wait, 20);
  }
  return wait;
}

void Node::startNext() {
  for (int i = 0; i < historyCount_; i++) {
    if (history_[i].state != State::Pending) continue;
    history_[i].sentAt = clock_.getCurrentTimeUnique();
    flight_ = Flight();
    flight_.message = history_[i].id;
    flight_.active = true;
    launch(history_[i]);
    return;
  }
}

void Node::launch(Record &record) {
  flight_.onAir = false;
  flight_.deadline = futureMillis(kQueueTimeoutMs);
  bool queued = false;
  const int index = findChannel(record.conversation);
  if (index >= 0) {
    ChannelDetails details;
    getChannel(index, details);
    queued = sendGroupMessage(record.sentAt, details.channel, settings_.name, record.text, strlen(record.text));
  } else if (ContactInfo *contact = findContact(record.conversation)) {
    if (flight_.attempt == kAttempts - 1) resetPathTo(*contact);  // the known path may be outdated
    queued = sendMessage(*contact, record.sentAt, flight_.attempt, record.text, flight_.acks[flight_.attempt],
                         flight_.ackTimeout) != MSG_SEND_FAILED;
  }
  if (!queued) finish(State::Failed);
}

void Node::attemptFailed() {
  Record *record = findRecord(flight_.message);
  if (!record || flight_.attempt + 1 >= kAttempts) return finish(State::Failed);
  flight_.attempt++;
  launch(*record);
}

void Node::finish(State state) {
  flight_.active = false;
  if (Record *record = findRecord(flight_.message)) {
    record->state = state;
    historyChanged();
  }
}

// The only text packets transmitted are the user's own: nothing is repeated.
void Node::sent(mesh::Packet *packet, bool ok) {
  const uint8_t type = packet->getPayloadType();
  if (!flight_.active || flight_.onAir || (type != PAYLOAD_TYPE_TXT_MSG && type != PAYLOAD_TYPE_GRP_TXT)) return;
  if (type == PAYLOAD_TYPE_GRP_TXT) return finish(ok ? State::Sent : State::Failed);
  flight_.onAir = true;
  flight_.deadline = futureMillis(ok ? flight_.ackTimeout : 0);
  Record *record = findRecord(flight_.message);
  if (ok && record && record->state == State::Pending) {
    record->state = State::Sent;
    historyChanged();
  }
}

ContactInfo *Node::processAck(const uint8_t *data) {
  if (!flight_.message) return nullptr;
  for (int i = 0; i <= flight_.attempt; i++) {
    if (memcmp(data, &flight_.acks[i], 4) != 0) continue;
    Record *record = findRecord(flight_.message);
    if (!record) return nullptr;
    if (record->state != State::Delivered) finish(State::Delivered);
    return findContact(record->conversation);
  }
  return nullptr;
}

// Same delays as MeshCore's companion app.
uint32_t Node::calcFloodTimeoutMillisFor(uint32_t airtime) const { return 500 + 16 * airtime; }
uint32_t Node::calcDirectTimeoutMillisFor(uint32_t airtime, uint8_t pathLength) const {
  return 500 + (6 * airtime + 250) * ((pathLength & 63) + 1);
}

// --- Receiving ----------------------------------------------------------------

mesh::DispatcherAction Node::onRecvPacket(mesh::Packet *packet) {
  // Only what messaging needs: the rest is not even decoded.
  switch (packet->getPayloadType()) {
    case PAYLOAD_TYPE_ACK:
    case PAYLOAD_TYPE_PATH:
    case PAYLOAD_TYPE_TXT_MSG:
    case PAYLOAD_TYPE_GRP_TXT:
    case PAYLOAD_TYPE_ADVERT:
    case PAYLOAD_TYPE_MULTIPART:
      return BaseChatMesh::onRecvPacket(packet);
    default:
      return ACTION_RELEASE;
  }
}

void Node::onMessageRecv(const ContactInfo &contact, mesh::Packet *, uint32_t sentAt, const char *text) {
  contactsDirty = true;
  receive(idOf(contact), sentAt, "", text);
}

void Node::onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *, uint32_t sentAt, const char *text) {
  char author[kNameSize] = "?";
  const char *separator = strstr(text, ": ");
  if (separator && separator > text && separator - text < static_cast<int>(kNameSize)) {
    const std::string raw(text, separator);
    if (!clean(author, sizeof author, raw.c_str())) strcpy(author, "?");
    text = separator + 2;
  }
  receive(idOf(channel), sentAt, author, text);
}

void Node::receive(Id conversation, uint32_t sentAt, const char *author, const char *text) {
  char cleaned[kTextSize];
  if (!clean(cleaned, sizeof cleaned, text)) return;
  // If our acknowledgement was lost, the sender tries again with the same time.
  for (int i = 0; i < historyCount_; i++) {
    const Record &r = history_[i];
    if (r.conversation == conversation && r.state == State::Received && r.sentAt == sentAt &&
        !strcmp(r.author, author) && !strcmp(r.text, cleaned))
      return;
  }
  Record &record = addRecord(conversation, author, cleaned);
  record.sentAt = sentAt;
  record.state = State::Received;
  record.unread = true;
  unread_++;
  historyChanged();
}

void Node::onDiscoveredContact(ContactInfo &contact, bool, uint8_t, const uint8_t *) {
  if (contact.type != ADV_TYPE_CHAT) return;  // repeaters and sensors: heard, not kept
  contactsDirty = true;
  revision_++;
}

void Node::onContactOverwrite(const uint8_t *key) {
  Id id;
  memcpy(&id, key, sizeof id);
  removeRecords(id);
}

// --- Contacts and channels ----------------------------------------------------

Id Node::idOf(const ContactInfo &contact) const {
  Id id;
  memcpy(&id, contact.id.pub_key, sizeof id);
  return id;
}

Id Node::idOf(const mesh::GroupChannel &channel) const {
  Id id;
  mesh::Utils::sha256(reinterpret_cast<uint8_t *>(&id), sizeof id, channel.secret, sizeof channel.secret);
  return id;
}

ContactInfo *Node::findContact(Id id) {
  return lookupContactByPubKey(reinterpret_cast<const uint8_t *>(&id), sizeof id);
}

int Node::findChannel(Id id) {
  ChannelDetails details;
  for (int i = 0; getChannel(i, details); i++)
    if (details.name[0] && idOf(details.channel) == id) return i;
  return -1;
}

bool Node::setChannelKey(int index, const char *name, const uint8_t key[16]) {
  ChannelDetails details = {};
  clean(details.name, sizeof details.name, name);
  memcpy(details.channel.secret, key, 16);
  return details.name[0] && setChannel(index, details);
}

Result Node::joinChannel(const char *name) {
  char hashtag[kNameSize] = "#";
  size_t n = 1;
  for (; *name && n < sizeof hashtag - 1; name++) {
    const char c = *name >= 'A' && *name <= 'Z' ? *name + 32 : *name == ' ' ? '-' : *name;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') hashtag[n++] = c;
  }
  hashtag[n] = 0;
  if (n == 1) return Result::Unknown;
  uint8_t key[16];
  mesh::Utils::sha256(key, sizeof key, reinterpret_cast<const uint8_t *>(hashtag), n);

  int slot = -1;
  ChannelDetails details;
  for (int i = 0; getChannel(i, details); i++) {
    if (!details.name[0]) {
      if (slot < 0) slot = i;
    } else if (!memcmp(details.channel.secret, key, sizeof key)) {
      return Result::Ok;
    }
  }
  if (slot < 0) return Result::Full;
  setChannelKey(slot, hashtag, key);
  settingsDirty = true;
  revision_++;
  return Result::Ok;
}

void Node::forget(Id conversation) {
  const int index = findChannel(conversation);
  if (index == 0) return;  // the Public channel stays
  if (index > 0) {
    setChannel(index, ChannelDetails());
    settingsDirty = true;
  } else if (ContactInfo *contact = findContact(conversation)) {
    removeContact(*contact);
    contactsDirty = true;
  }
  removeRecords(conversation);
}

// --- History ------------------------------------------------------------------

Node::Record *Node::findRecord(uint32_t id) {
  for (int i = 0; i < historyCount_; i++)
    if (history_[i].id == id) return &history_[i];
  return nullptr;
}

Node::Record &Node::addRecord(Id conversation, const char *author, const char *text) {
  if (historyCount_ == kHistory) {
    // The chattiest conversation loses its oldest message: a flooded channel
    // does not erase the others.
    int victim = 0, most = 0;
    for (int i = 0; i < historyCount_; i++) {
      int same = 0;
      for (int j = i; j < historyCount_; j++) same += history_[j].conversation == history_[i].conversation;
      if (same > most) {
        most = same;
        victim = i;
      }
    }
    removeRecord(victim);
  }
  Record &r = history_[historyCount_++];
  memset(&r, 0, sizeof r);
  r.conversation = conversation;
  r.id = ++lastId_;
  r.at = clock_.wall();
  clean(r.author, sizeof r.author, author);
  clean(r.text, sizeof r.text, text);
  return r;
}

void Node::removeRecord(int index) {
  unread_ -= history_[index].unread;
  historyCount_--;
  memmove(&history_[index], &history_[index + 1], (historyCount_ - index) * sizeof(Record));
}

void Node::removeRecords(Id conversation) {
  for (int i = historyCount_ - 1; i >= 0; i--)
    if (history_[i].conversation == conversation) removeRecord(i);
  if (flight_.active && !findRecord(flight_.message)) {
    pool_.dropOutbound();
    flight_ = Flight();
  }
  historyChanged();
}

void Node::historyChanged() {
  historyDirty = true;
  revision_++;
}

// --- Interface ----------------------------------------------------------------

Status Node::status() {
  Status s = {};
  s.radio = true;
  s.consent = settings_.consent;
  s.powerDbm = settings_.power;
  s.airtimeMs = gate_.used();
  s.airtimeLimitMs = kAirtimeLimitMs;
  s.contacts = getNumContacts();
  strcpy(s.name, settings_.name);
  mesh::Utils::toHex(s.key, self_id.pub_key, 8);
  return s;
}

std::vector<Conversation> Node::conversations() {
  struct Entry {
    int last;  // index of the last message, -1 if none
    Conversation c;
  };
  std::vector<Entry> entries;
  entries.reserve(MAX_GROUP_CHANNELS + getNumContacts());
  const auto add = [&](Id id, bool channel, const char *name) -> Conversation & {
    Entry e = {-1, {}};
    e.c.id = id;
    e.c.channel = channel;
    clean(e.c.name, sizeof e.c.name, name);
    for (int i = 0; i < historyCount_; i++) {
      if (history_[i].conversation != id) continue;
      e.last = i;
      e.c.unread += history_[i].unread;
    }
    if (e.last >= 0) {
      e.c.at = history_[e.last].at;
      clean(e.c.preview, sizeof e.c.preview, history_[e.last].text);
    }
    entries.push_back(e);
    return entries.back().c;
  };

  ChannelDetails details;
  for (int i = 0; getChannel(i, details); i++)
    if (details.name[0]) add(idOf(details.channel), true, details.name);
  ContactInfo contact;
  for (ContactsIterator it = startContactsIterator(); it.hasNext(this, contact);) {
    Conversation &c = add(idOf(contact), false, contact.name);
    mesh::Utils::toHex(c.key, contact.id.pub_key, 2);
    if (!c.name[0]) strcpy(c.name, c.key);
  }
  // Without messages, the order does not depend on received announcements: the screen does not move for nothing.
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.last != b.last) return a.last > b.last;
    if (a.c.channel != b.c.channel) return a.c.channel;
    const int order = strcmp(a.c.name, b.c.name);
    return order ? order < 0 : a.c.id < b.c.id;
  });
  std::vector<Conversation> out;
  out.reserve(entries.size());
  for (const Entry &e : entries) out.push_back(e.c);
  return out;
}

std::vector<Message> Node::messages(Id conversation) const {
  int n = 0;
  for (int i = 0; i < historyCount_; i++) n += history_[i].conversation == conversation;
  std::vector<Message> out;
  out.reserve(n);
  for (int i = 0; i < historyCount_; i++) {
    const Record &r = history_[i];
    if (r.conversation != conversation) continue;
    Message m = {r.id, r.state, r.at, {}, {}};
    memcpy(m.author, r.author, sizeof m.author);
    memcpy(m.text, r.text, sizeof m.text);
    out.push_back(m);
  }
  return out;
}

void Node::markRead(Id conversation) {
  bool changed = false;
  for (int i = 0; i < historyCount_; i++) {
    Record &r = history_[i];
    if (r.conversation != conversation || !r.unread) continue;
    r.unread = false;
    unread_--;
    changed = true;
  }
  if (changed) historyChanged();
}

size_t Node::maxText(Id conversation) {
  return findChannel(conversation) < 0 ? MAX_TEXT_LEN : MAX_TEXT_LEN - strlen(settings_.name) - 2;  // "name: "
}

Result Node::ready() {
  if (!gate_.allowed) return Result::Forbidden;
  return gate_.used() + airtimeMs(MAX_TRANS_UNIT) > kAirtimeLimitMs ? Result::AirtimeSpent : Result::Ok;
}

Result Node::send(Id conversation, const char *text) {
  const Result result = ready();
  if (result != Result::Ok) return result;
  if (strlen(text) > maxText(conversation)) return Result::TooLong;
  ContactInfo *contact = nullptr;
  if (findChannel(conversation) < 0 && !(contact = findContact(conversation))) return Result::Unknown;
  char cleaned[kTextSize];
  if (!clean(cleaned, sizeof cleaned, text)) return Result::Unknown;
  if (contact && !(contact->flags & kFavourite)) {
    contact->flags |= kFavourite;
    contactsDirty = true;
  }
  addRecord(conversation, "", cleaned).state = State::Pending;
  historyChanged();
  return Result::Ok;
}

Result Node::retry(uint32_t message) {
  const Result result = ready();
  if (result != Result::Ok) return result;
  Record *record = findRecord(message);
  if (!record || record->state != State::Failed) return Result::Unknown;
  record->state = State::Pending;
  historyChanged();
  return Result::Ok;
}

Result Node::announce() {
  const Result result = ready();
  if (result != Result::Ok) return result;
  const unsigned long now = millis_.getMillis();
  if (announced_ && now - announcedAt_ < kAnnouncePeriodMs) return Result::TooSoon;
  mesh::Packet *packet = createSelfAdvert(settings_.name);
  if (!packet) return Result::Full;
  sendFlood(packet);
  announced_ = true;
  announcedAt_ = now;
  return Result::Ok;
}

bool Node::setName(const char *name) {
  std::string kept;
  for (const char *c = name; *c; c++)
    if (!strchr("[]\\:,?*", *c)) kept += *c;  // forbidden by MeshCore
  char cleaned[kNameSize];
  if (!clean(cleaned, sizeof cleaned, kept.c_str())) return false;
  strcpy(settings_.name, cleaned);
  settingsDirty = true;
  revision_++;
  return true;
}

void Node::setTransmit(bool allowed) {
  settings_.consent = allowed ? Consent::Granted : Consent::Refused;
  gate_.allowed = allowed;
  if (!allowed) {
    // Nothing may go out later, when transmission is enabled again.
    pool_.dropOutbound();
    flight_ = Flight();
    for (int i = 0; i < historyCount_; i++)
      if (history_[i].state == State::Pending) history_[i].state = State::Failed;
    historyDirty = true;
  }
  settingsDirty = true;
  revision_++;
}

void Node::setPower(int dbm) {
  settings_.power = std::min(std::max(dbm, kPowers[0]), kPowers[sizeof kPowers / sizeof *kPowers - 1]);
  settingsDirty = true;
  revision_++;
}

const char *describe(Result result) {
  switch (result) {
    case Result::Ok:
      return "";
    case Result::NoRadio:
      return "No radio";
    case Result::Forbidden:
      return "Transmission is disabled";
    case Result::AirtimeSpent:
      return "Airtime used up, try again later";
    case Result::TooSoon:
      return "Already announced, wait a minute";
    case Result::TooLong:
      return "Message too long";
    case Result::Unknown:
      return "Cannot send";
    case Result::Full:
      return "No room left";
  }
  return "";
}

// --- Saving -------------------------------------------------------------------

namespace {

constexpr size_t kSealSize = 8;

// Type and version, contents, then digest: a truncated file or one in another format is refused.
std::string seal(uint32_t kind, const std::string &body) {
  std::string out(reinterpret_cast<const char *>(&kind), sizeof kind);
  out += body;
  uint8_t digest[kSealSize];
  mesh::Utils::sha256(digest, sizeof digest, reinterpret_cast<const uint8_t *>(out.data()), out.size());
  out.append(reinterpret_cast<const char *>(digest), sizeof digest);
  return out;
}

bool unseal(uint32_t kind, const std::string &data, const char **body, size_t *size) {
  if (data.size() < sizeof kind + kSealSize || memcmp(data.data(), &kind, sizeof kind) != 0) return false;
  const size_t signedSize = data.size() - kSealSize;
  uint8_t digest[kSealSize];
  mesh::Utils::sha256(digest, sizeof digest, reinterpret_cast<const uint8_t *>(data.data()), signedSize);
  if (memcmp(digest, data.data() + signedSize, sizeof digest) != 0) return false;
  *body = data.data() + sizeof kind;
  *size = signedSize - sizeof kind;
  return true;
}

template <class T>
void append(std::string &out, const T &value) {
  out.append(reinterpret_cast<const char *>(&value), sizeof value);
}

constexpr uint32_t kIdentityKind = 0x3149534D, kSettingsKind = 0x3153534D, kContactsKind = 0x3143534D,
                   kHistoryKind = 0x3148534D;

struct SavedSettings {
  char name[kNameSize];
  uint8_t consent, power, reserved[2];
  struct {
    char name[kNameSize];
    uint8_t key[16];
  } channels[MAX_GROUP_CHANNELS];
};

struct SavedContact {
  uint8_t key[PUB_KEY_SIZE];
  char name[kNameSize];
  uint8_t type, flags, pathLength, reserved;
  uint8_t path[MAX_PATH_SIZE];
  uint32_t announcedAt, heardAt;
};

}  // namespace

void Node::createIdentity(mesh::RNG &entropy) {
  do {
    self_id = mesh::LocalIdentity(&entropy);
  } while (self_id.pub_key[0] == 0x00 || self_id.pub_key[0] == 0xFF);  // reserved by MeshCore
}

std::string Node::saveIdentity() {
  uint8_t key[PRV_KEY_SIZE];
  self_id.writeTo(key, sizeof key);
  return seal(kIdentityKind, std::string(reinterpret_cast<const char *>(key), sizeof key));
}

bool Node::loadIdentity(const std::string &data) {
  const char *body;
  size_t size;
  if (!unseal(kIdentityKind, data, &body, &size) || size != PRV_KEY_SIZE) return false;
  self_id.readFrom(reinterpret_cast<const uint8_t *>(body), size);  // recomputes the public key
  return true;
}

std::string Node::saveSettings() const {
  SavedSettings s = {};
  memcpy(s.name, settings_.name, sizeof s.name);
  s.consent = static_cast<uint8_t>(settings_.consent);
  s.power = settings_.power;
  ChannelDetails details;
  for (int i = 0; const_cast<Node *>(this)->getChannel(i, details); i++) {
    memcpy(s.channels[i].name, details.name, sizeof details.name);
    memcpy(s.channels[i].key, details.channel.secret, sizeof s.channels[i].key);
  }
  std::string body;
  append(body, s);
  return seal(kSettingsKind, body);
}

bool Node::loadSettings(const std::string &data) {
  const char *body;
  size_t size;
  SavedSettings s;
  if (!unseal(kSettingsKind, data, &body, &size) || size != sizeof s) return false;
  memcpy(&s, body, sizeof s);
  s.name[sizeof s.name - 1] = 0;
  strcpy(settings_.name, s.name);
  settings_.consent =
      s.consent <= static_cast<uint8_t>(Consent::Granted) ? static_cast<Consent>(s.consent) : Consent::Unasked;
  setPower(s.power);
  for (int i = 1; i < MAX_GROUP_CHANNELS; i++) {
    s.channels[i].name[kNameSize - 1] = 0;
    setChannelKey(i, s.channels[i].name, s.channels[i].key);
  }
  settingsDirty = false;
  return true;
}

std::string Node::saveContacts() {
  std::string body;
  body.reserve(sizeof(uint32_t) + getNumContacts() * sizeof(SavedContact));
  append(body, clock_.getCurrentTime());
  ContactInfo c;
  for (ContactsIterator it = startContactsIterator(); it.hasNext(this, c);) {
    SavedContact s = {};
    memcpy(s.key, c.id.pub_key, sizeof s.key);
    memcpy(s.name, c.name, sizeof s.name);
    s.type = c.type;
    s.flags = c.flags;
    s.pathLength = c.out_path_len;
    memcpy(s.path, c.out_path, sizeof s.path);
    s.announcedAt = c.last_advert_timestamp;
    s.heardAt = c.lastmod;
    append(body, s);
  }
  return seal(kContactsKind, body);
}

bool Node::loadContacts(const std::string &data) {
  const char *body;
  size_t size;
  uint32_t savedAt;
  if (!unseal(kContactsKind, data, &body, &size) || size < sizeof savedAt) return false;
  memcpy(&savedAt, body, sizeof savedAt);
  clock_.setFloor(savedAt + 2 * 60);  // after anything that may have been sent since the save
  for (size_t at = sizeof savedAt; at + sizeof(SavedContact) <= size; at += sizeof(SavedContact)) {
    SavedContact s;
    memcpy(&s, body + at, sizeof s);
    ContactInfo c = {};
    memcpy(c.id.pub_key, s.key, sizeof s.key);
    memcpy(c.name, s.name, sizeof s.name);
    c.name[sizeof c.name - 1] = 0;
    c.type = s.type;
    c.flags = s.flags;
    c.out_path_len = mesh::Packet::isValidPathLen(s.pathLength) ? s.pathLength : OUT_PATH_UNKNOWN;
    memcpy(c.out_path, s.path, sizeof s.path);
    c.last_advert_timestamp = s.announcedAt;
    c.lastmod = s.heardAt;
    if (c.type != ADV_TYPE_CHAT || !addContact(c)) break;
  }
  return true;
}

std::string Node::saveHistory() const {
  return seal(kHistoryKind, std::string(reinterpret_cast<const char *>(history_), historyCount_ * sizeof(Record)));
}

bool Node::loadHistory(const std::string &data) {
  const char *body;
  size_t size;
  if (!unseal(kHistoryKind, data, &body, &size) || size % sizeof(Record) || size > sizeof history_) return false;
  memcpy(history_, body, size);
  historyCount_ = size / sizeof(Record);
  unread_ = 0;
  for (int i = 0; i < historyCount_; i++) {
    Record &r = history_[i];
    r.author[sizeof r.author - 1] = r.text[sizeof r.text - 1] = 0;
    if (r.state == State::Pending) r.state = State::Failed;  // the board stopped before sending
    lastId_ = std::max(lastId_, r.id);
    unread_ += r.unread;
  }
  return true;
}

}  // namespace messaging
