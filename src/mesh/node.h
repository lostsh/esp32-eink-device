// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The device's MeshCore node: protocol, contacts, history, transmission limits.
// No hardware here, so that two nodes can be connected in a test on PC. Nothing is
// protected against concurrent access: that is the service's job.
#include <helpers/BaseChatMesh.h>
#include <helpers/SimpleMeshTables.h>

#include <string>

#include "radio_plan.h"
#include "service.h"

namespace messaging {

// Airtime over the past hour, minute by minute.
class Airtime {
 public:
  void add(uint32_t now, uint32_t ms);
  uint32_t used(uint32_t now);

 private:
  void advance(uint32_t now);
  uint32_t minutes_[61] = {};  // the current minute and the previous 60
  uint32_t start_ = 0;         // start of the current minute
  int index_ = 0;
};

// The only way to the transmitter. Refuses to transmit without consent or beyond the legal airtime.
class Gate : public mesh::Radio {
 public:
  Gate(mesh::Radio &radio, mesh::MillisecondClock &clock) : radio_(radio), clock_(clock) {}

  bool allowed = false;
  bool sending() const { return sending_; }
  uint32_t used() { return airtime_.used(clock_.getMillis()); }
  void charge(uint32_t ms) { airtime_.add(clock_.getMillis(), ms); }

  void begin() override { radio_.begin(); }
  int recvRaw(uint8_t *bytes, int size) override { return radio_.recvRaw(bytes, size); }
  uint32_t getEstAirtimeFor(int length) override { return airtimeMs(length); }
  float packetScore(float, int) override { return 1; }
  bool startSendRaw(const uint8_t *bytes, int length) override;
  bool isSendComplete() override { return radio_.isSendComplete(); }
  void onSendFinished() override;
  bool isInRecvMode() const override { return !sending_; }
  bool isReceiving() override { return radio_.isReceiving(); }
  float getLastRSSI() const override { return radio_.getLastRSSI(); }
  float getLastSNR() const override { return radio_.getLastSNR(); }
  int getNoiseFloor() const override { return radio_.getNoiseFloor(); }

 private:
  mesh::Radio &radio_;
  mesh::MillisecondClock &clock_;
  Airtime airtime_;
  bool sending_ = false;
};

// Fixed packet pool, and queues.
class PacketPool : public mesh::PacketManager {
 public:
  explicit PacketPool(Gate &gate) : gate_(gate) {}
  uint32_t nextDue(uint32_t now) const;  // ms until the next packet to process, UINT32_MAX if none
  void dropOutbound();

  mesh::Packet *allocNew() override;
  void free(mesh::Packet *packet) override;
  void queueOutbound(mesh::Packet *packet, uint8_t priority, uint32_t due) override;
  mesh::Packet *getNextOutbound(uint32_t now) override { return take(Out, now); }
  int getOutboundCount(uint32_t now) const override;
  int getOutboundTotal() const override { return count(Out); }
  int getFreeCount() const override { return count(Free); }
  mesh::Packet *getOutboundByIdx(int) override { return nullptr; }  // never called by the core
  mesh::Packet *removeOutboundByIdx(int) override { return nullptr; }
  void queueInbound(mesh::Packet *packet, uint32_t due) override;
  mesh::Packet *getNextInbound(uint32_t now) override { return take(In, now); }

 private:
  enum Use : uint8_t { Free, Held, Out, In };
  struct Slot {
    mesh::Packet packet;
    Use use = Free;
    uint8_t priority = 0;
    uint32_t due = 0;
  };
  Slot *slotOf(mesh::Packet *packet);
  mesh::Packet *take(Use use, uint32_t now);
  int count(Use use) const;

  Gate &gate_;
  Slot slots_[16];
};

// System time, or failing that a plausible time that never goes back: the other nodes
// ignore an announcement older than the previous one.
class Clock : public mesh::RTCClock {
 public:
  Clock(uint32_t (*wall)(), mesh::MillisecondClock &millis) : wall_(wall), millis_(millis) {}
  uint32_t wall() const;  // 0 if the time is unknown
  uint32_t getCurrentTime() override;
  void setCurrentTime(uint32_t) override {}  // the system time belongs to the rest of the firmware
  void setFloor(uint32_t time) { floor_ = time; }

 private:
  uint32_t (*wall_)();
  mesh::MillisecondClock &millis_;
  uint32_t floor_ = 0;
};

class Node : private BaseChatMesh {
 public:
  Node(mesh::Radio &radio, mesh::MillisecondClock &millis, mesh::RNG &rng, uint32_t (*wall)());

  // Once the identity and the files are loaded.
  void begin();
  void loop();
  bool sending() const { return gate_.sending(); }
  // Transmission in progress, pending, or an answer is expected.
  bool busy();
  // Possible wait before the next loop(), UINT32_MAX if only a received packet matters.
  uint32_t waitMs();

  // --- Saving: each blob is opaque, a damaged blob is refused as a whole. ---
  void createIdentity(mesh::RNG &entropy);
  std::string saveIdentity();
  bool loadIdentity(const std::string &data);
  std::string saveSettings() const;
  bool loadSettings(const std::string &data);
  std::string saveContacts();
  bool loadContacts(const std::string &data);
  std::string saveHistory() const;
  bool loadHistory(const std::string &data);
  std::string savePeers() const;
  bool loadPeers(const std::string &data);  // after the contacts: they take its place if it is missing
  std::string saveDrafts() const;
  bool loadDrafts(const std::string &data);
  bool settingsDirty = false, contactsDirty = false, historyDirty = false, peersDirty = false, draftsDirty = false;
  // Airtime to restore after a restart.
  uint32_t airtimeUsed() { return gate_.used(); }
  void restoreAirtime(uint32_t ms) { gate_.charge(ms); }

  // --- See service.h ---
  uint32_t revision() const { return revision_; }
  int unread() const { return unread_; }
  Status status();
  std::vector<Conversation> conversations();
  std::vector<Message> messages(Id conversation) const;
  void markRead(Id conversation, uint32_t last = UINT32_MAX);
  std::string lastSender();
  std::string draft(Id conversation) const;
  void setDraft(Id conversation, const std::string &text);
  std::vector<Peer> peers();
  Reception reception();
  Test test() const { return probe_.test; }
  uint32_t testCost(Id peer);
  Result testLink(Id peer);
  Result search();
  Result addContact(Id peer);
  size_t maxText(Id conversation);
  Result send(Id conversation, const char *text);
  Result retry(uint32_t message);
  Result announce();
  Result joinChannel(const char *name);
  void forget(Id conversation);
  bool setName(const char *name);
  void setTransmit(bool allowed);
  void setPower(int dbm);
  void setRegion(Region region);
  int power() const { return settings_.power; }

 private:
  static constexpr int kHistory = 200;
  static constexpr int kAttempts = 3;
  static constexpr int kPeers = 100, kDrafts = 8, kRelays = 24, kEchoes = 4, kFound = 16;
  static constexpr int kKeptPath = 16;  // bytes

  // Written as is in the history file: same layout as in the first version, whose last byte was padding.
  struct Record {
    Id conversation;
    uint32_t id;
    uint32_t at;      // on our clock, 0 if unknown
    uint32_t sentAt;  // on the sender's clock: recognizes a message already received
    State state;
    bool unread;
    char author[kNameSize];
    char text[kTextSize];
    uint8_t radio;  // kAired, and the number of times it was heard repeated
  };
  static_assert(sizeof(Record) == 216, "the history of the users could not be read any more");
  static constexpr uint8_t kAired = 0x80;

  struct Draft {
    Id conversation;
    char text[kTextSize];
  };

  // Also written as is.
  struct Heard {
    uint8_t key[PUB_KEY_SIZE];
    char name[kNameSize];
    uint32_t announcedAt;  // on its clock
    uint32_t at, testedAt;
    int32_t latitude, longitude;  // millionths of a degree
    uint8_t kind;
    uint8_t pathLength;  // as in a packet, kNoPath if unknown
    int8_t rssi, snr;    // snr: quarters of a dB, like the two others
    int8_t snrThere, snrBack;
    uint8_t testHops;  // on the way when it was tested
    uint8_t reserved;
    uint8_t path[kKeptPath];  // from the device to us; empty if longer
  };
  static_assert(sizeof(Heard) == 108, "the list of the devices heard could not be read any more");
  static constexpr uint8_t kNoPath = 0xFF;
  static constexpr int8_t kNoSnr = INT8_MIN;

  // Repeater whose own transmission was received, known by the first bytes of its key.
  struct Relay {
    uint8_t key[3];
    uint8_t size;  // 0: free
    uint32_t at;   // millis()
    int8_t rssi, snr;
  };

  // Packet of ours that a repeater may pass on within our hearing.
  struct Echo {
    uint8_t hash[MAX_HASH_SIZE];
    uint32_t message;  // 0: announcement
    uint8_t type;
    uint8_t count;
    uint8_t by[8];
  };

  struct Probe {
    Test test = {};
    uint32_t tag = 0, code = 0;
    uint32_t wait = 0;  // for the answer, in ms
    unsigned long deadline = 0;
    int entries = 0;  // stations on the way there and back, for a trace
    Id found[kFound] = {};
    bool active() const { return test.state == Test::Queued || test.state == Test::Waiting; }
  };

  struct Ask {
    bool done = false;
    uint32_t at = 0;  // millis()
  };

  struct Settings {
    char name[kNameSize] = "";
    Consent consent = Consent::Unasked;
    uint8_t power = kDefaultPower;
    Region region = Region::None;
  };

  // Message being sent. Kept after the end: a late acknowledgement is still recognized.
  struct Flight {
    uint32_t message = 0;
    bool active = false;
    bool onAir = false;  // transmitted, acknowledgement expected
    int attempt = 0;
    uint32_t acks[kAttempts] = {};
    uint32_t ackTimeout = 0;
    unsigned long deadline = 0;
  };

  Id idOf(const ContactInfo &contact) const;
  Id idOf(const mesh::GroupChannel &channel) const;
  ContactInfo *findContact(Id id);
  int findChannel(Id id);
  int channelCount();
  Result ready();  // Ok if a message can be sent
  bool setChannelKey(int index, const char *name, const uint8_t key[16]);

  Record *findRecord(uint32_t id);
  Record &addRecord(Id conversation, const char *author, const char *text);
  void removeRecord(int index);
  void removeRecords(Id conversation);
  void receive(Id conversation, uint32_t sentAt, const char *author, const char *text);
  void historyChanged();

  void startNext();
  void launch(Record &record);
  void attemptFailed();
  void finish(State state);
  void sent(mesh::Packet *packet, bool ok);
  void dropQueue();
  void flood(mesh::Packet *packet, uint32_t delayMs);

  // --- peers.cpp ---
  Heard *findPeer(Id id);
  Heard &hear(const uint8_t *key, uint8_t kind);
  void measure(Heard &peer, uint8_t pathLength, const uint8_t *path);
  void onRelay(const uint8_t *key, int size);
  void watch(const mesh::Packet *packet, uint32_t message);
  void listenForEcho(const mesh::Packet *packet);
  int tracePath(const Heard &peer, uint8_t *out, uint8_t *flags) const;
  Result startProbe(Id peer);
  bool tooSoon(Ask &last);
  void endProbe(Test::State state);
  void dropDraft(Id conversation);

  // --- MeshCore ---
  mesh::DispatcherAction onRecvPacket(mesh::Packet *packet) override;
  bool allowPacketForward(const mesh::Packet *) override { return false; }  // no repeating
  void sendFloodScoped(const ContactInfo &, mesh::Packet *packet, uint32_t delayMs) override { flood(packet, delayMs); }
  void sendFloodScoped(const mesh::GroupChannel &, mesh::Packet *packet, uint32_t delayMs) override {
    flood(packet, delayMs);
  }
  void logRxRaw(float, float, const uint8_t *, int) override;
  void onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t code, uint8_t flags, const uint8_t *snrs,
                   const uint8_t *path, uint8_t length) override;
  void onControlDataRecv(mesh::Packet *packet) override;
  bool onContactPathRecv(ContactInfo &from, uint8_t *in, uint8_t inLength, uint8_t *out, uint8_t outLength,
                         uint8_t extraType, uint8_t *extra, uint8_t extraLength) override;
  float getAirtimeBudgetFactor() const override { return kHourMs / kAirtimeLimitMs - 1; }
  int calcRxDelay(float, uint32_t) const override { return 0; }
  bool shouldAutoAddContactType(uint8_t type) const override { return type == ADV_TYPE_CHAT; }
  bool shouldOverwriteWhenFull() const override { return true; }
  void onContactOverwrite(const uint8_t *key) override;
  void onDiscoveredContact(ContactInfo &contact, bool, uint8_t pathLength, const uint8_t *path) override;
  void onContactPathUpdated(const ContactInfo &) override { contactsDirty = true; }
  ContactInfo *processAck(const uint8_t *data) override;
  void onMessageRecv(const ContactInfo &contact, mesh::Packet *packet, uint32_t sentAt, const char *text) override;
  void onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *, uint32_t sentAt,
                            const char *text) override;
  void logTx(mesh::Packet *packet, int) override { sent(packet, true); }
  void logTxFail(mesh::Packet *packet, int) override { sent(packet, false); }
  uint32_t calcFloodTimeoutMillisFor(uint32_t airtime) const override;
  uint32_t calcDirectTimeoutMillisFor(uint32_t airtime, uint8_t pathLength) const override;
  // Remote commands, telemetry, rooms: not supported.
  void onCommandDataRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *) override {}
  void onCLICommandRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *, char *) override {}
  void onSignedMessageRecv(const ContactInfo &, mesh::Packet *, uint32_t, const uint8_t *, const char *) override {}
  uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override { return 0; }
  void onContactResponse(const ContactInfo &, const uint8_t *, uint8_t) override {}
  void onSendTimeout() override {}  // see Flight

  mesh::MillisecondClock &millis_;
  Gate gate_;
  PacketPool pool_;
  SimpleMeshTables seen_;
  Clock clock_;
  Settings settings_;
  Flight flight_;
  Probe probe_;
  Ask search_, personTest_;
  Heard peers_[kPeers];  // last heard first
  int peerCount_ = 0;
  Relay relays_[kRelays] = {};
  Echo echoes_[kEchoes] = {};
  int nextEcho_ = 0;
  Draft drafts_[kDrafts];  // last written at the end
  int draftCount_ = 0;
  bool heard_ = false;
  uint32_t heardAt_ = 0, heardMs_ = 0;  // last packet: wall(), millis()
  State announcement_ = State::Failed;
  uint32_t announcementAt_ = 0;
  uint8_t announcementRepeats_ = 0;
  Record history_[kHistory];
  int historyCount_ = 0;
  uint32_t lastId_ = 0;
  uint32_t revision_ = 1;
  int unread_ = 0;
  bool announced_ = false;
  unsigned long announcedAt_ = 0;
};

}  // namespace messaging
