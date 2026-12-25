// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Simulator messaging: real MeshCore nodes linked by a simulated radio, with airtime,
// collisions and losses. Station 0 is the device shown on screen.
#include <functional>
#include <queue>
#include <string>
#include <vector>

#include "mesh/node.h"

class Station;

class Ether {
 public:
  uint32_t now = 1000;
  uint32_t epoch = 1798207500;  // December 25, 2026 at 14:05 UTC; 0: time unknown
  std::vector<Station *> stations;
  std::function<bool(int from, int to)> hears = [](int, int) { return true; };
  int transmissions = 0;

  // Advances time, calling each node only when it asked for it, as on the board.
  void run(uint32_t ms);
  void broadcast(const Station *from, const std::string &packet);
  int indexOf(const Station *station) const;
  bool audible(const Station *from, const Station *to) const { return from != to && hears(indexOf(from), indexOf(to)); }
};
extern Ether ether;

class Station : public mesh::Radio, public mesh::MillisecondClock, public mesh::RNG {
 public:
  Station();
  virtual ~Station();
  virtual void loop() = 0;
  virtual uint32_t waitMs() = 0;

  std::queue<std::string> inbox;
  uint32_t sendingUntil = 0;
  std::string outgoing;
  uint32_t wakeAt = 0;
  std::vector<std::pair<uint32_t, uint32_t>> sentAt;  // start and duration of each transmission

  unsigned long getMillis() override { return ether.now; }
  void random(uint8_t *out, size_t size) override;
  int recvRaw(uint8_t *bytes, int size) override;
  uint32_t getEstAirtimeFor(int length) override { return messaging::airtimeMs(length); }
  float packetScore(float, int) override { return 1; }
  bool startSendRaw(const uint8_t *bytes, int length) override;
  bool isSendComplete() override { return ether.now >= sendingUntil; }
  void onSendFinished() override { sendingUntil = 0; }
  bool isInRecvMode() const override { return !sendingUntil; }
  bool isReceiving() override;
};

// A device like ours.
class Device : public Station {
 public:
  explicit Device(const char *name, bool transmit = true);
  void loop() override { node.loop(); }
  uint32_t waitMs() override { return node.waitMs(); }
  messaging::Node node;
};

// A MeshCore repeater. Also used to craft malicious packets.
class Relay : public Station {
 public:
  Relay();
  void loop() override { mesh_.loop(); }
  uint32_t waitMs() override { return 5; }

  struct Mesh : mesh::Mesh {
    Mesh(mesh::Radio &radio, mesh::MillisecondClock &ms, mesh::RNG &rng, mesh::RTCClock &rtc, mesh::PacketManager &pool,
         mesh::MeshTables &seen)
        : mesh::Mesh(radio, ms, rng, rtc, pool, seen) {}
    bool allowPacketForward(const mesh::Packet *packet) override {
      return forward && !packet->isMarkedDoNotRetransmit();
    }
    float getAirtimeBudgetFactor() const override { return 0; }
    bool forward = true;
  };
  Mesh &mesh() { return mesh_; }

 private:
  messaging::Gate gate_;
  messaging::PacketPool pool_;
  SimpleMeshTables seen_;
  messaging::Clock clock_;
  Mesh mesh_;
};

Device &me();                                                              // the device shown on screen
messaging::Id conversationNamed(messaging::Node &node, const char *name);  // 0 if missing
