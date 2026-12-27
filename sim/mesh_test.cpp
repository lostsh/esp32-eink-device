// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// Protocol: real encrypted exchanges between MeshCore nodes, then hostile packets.
#include "mesh_test.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>

#include "fixtures.h"
#include "mesh/text.h"
#include "mesh_sim.h"
#include "sim.h"

using namespace messaging;

static Message last(Device &d, Id conversation) {
  const std::vector<Message> all = d.node.messages(conversation);
  return all.empty() ? Message{} : all.back();
}

static Peer peerNamed(Device &d, const char *name) {
  for (const Peer &p : d.node.peers())
    if (!strcmp(p.name, name)) return p;
  return {};
}

static uint32_t busiestHour(const Station &s) {
  uint32_t worst = 0;
  for (size_t i = 0; i < s.sentAt.size(); i++) {
    uint32_t sum = 0;
    for (size_t j = i; j < s.sentAt.size() && s.sentAt[j].first - s.sentAt[i].first < kHourMs; j++)
      sum += s.sentAt[j].second;
    worst = std::max(worst, sum);
  }
  return worst;
}

static void meet(Device &a, Device &b) {
  a.node.announce();
  ether.run(5000);
  b.node.announce();
  ether.run(5000);
}

static void testExchange() {
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  check(toBob && toAlice, "mesh: an announcement creates the contact on both sides");

  check(alice.node.send(toBob, "Salut, ça va ?") == Result::Ok, "mesh: message accepted");
  check(last(alice, toBob).state == State::Pending, "mesh: pending at first");
  check(alice.node.busy(), "mesh: busy until the acknowledgement arrives");
  ether.run(1000);
  check(last(alice, toBob).state == State::Sent, "mesh: then sent");
  ether.run(10000);
  check(last(alice, toBob).state == State::Delivered, "mesh: then delivered, on an encrypted acknowledgement");
  check(!strcmp(last(bob, toAlice).text, "Salut, ça va ?") && bob.node.unread() == 1,
        "mesh: received, decrypted, unread");
  bob.node.markRead(toAlice);
  check(bob.node.unread() == 0, "mesh: marked as read");
  ether.run(10000);
  check(!alice.node.busy() && alice.node.waitMs() == UINT32_MAX, "mesh: at rest, only a packet can wake it");

  std::string longest;
  while (longest.size() + 2 <= bob.node.maxText(toAlice)) longest += "é";
  check(longest.size() == 160 && bob.node.send(toAlice, longest.c_str()) == Result::Ok, "mesh: 160 bytes accepted");
  check(bob.node.send(toAlice, (longest + "e").c_str()) == Result::TooLong, "mesh: 161 bytes refused");
  ether.run(20000);
  check(last(alice, toBob).text == longest && last(bob, toAlice).state == State::Delivered,
        "mesh: longest message delivered");

  const Id publicId = conversationNamed(alice.node, "Public");
  std::string post(alice.node.maxText(publicId), 'x');
  alice.node.send(publicId, post.c_str());
  ether.run(20000);
  check(last(alice, publicId).state == State::Sent && last(bob, publicId).text == post &&
            !strcmp(last(bob, publicId).author, "Alice"),
        "mesh: Public channel, longest message, author shown");

  alice.node.joinChannel("#Test");
  bob.node.joinChannel("test");
  const Id hashtag = conversationNamed(alice.node, "#test");
  uint8_t key[16];
  mesh::Utils::sha256(key, 16, reinterpret_cast<const uint8_t *>("#test"), 5);
  check(key[0] == 0x9c && key[15] == 0x3f, "mesh: #test key matches the MeshCore documentation");
  alice.node.send(hashtag, "privé ? non");
  ether.run(10000);
  check(hashtag && !strcmp(last(bob, hashtag).text, "privé ? non"), "mesh: hashtag channel");

  const std::string identity = bob.node.saveIdentity(), settings = bob.node.saveSettings(),
                    contacts = bob.node.saveContacts(), history = bob.node.saveHistory();
  auto copy = std::make_unique<Device>("", false);
  check(copy->node.loadIdentity(identity) && copy->node.loadSettings(settings) && copy->node.loadContacts(contacts) &&
            copy->node.loadHistory(history),
        "mesh: reading back after a restart");
  copy->node.begin();
  check(!strcmp(copy->node.status().key, bob.node.status().key) && !strcmp(copy->node.status().name, "Bob") &&
            copy->node.status().consent == Consent::Granted && conversationNamed(copy->node, "Alice") == toAlice &&
            conversationNamed(copy->node, "#test") == hashtag && last(*copy, toAlice).text == longest,
        "mesh: identity, settings, contacts, channels and messages restored");
  bool refused = true;
  for (size_t i = 0; i < history.size(); i += 97) {
    std::string damaged = history;
    damaged[i] ^= 0x20;
    refused &= !copy->node.loadHistory(damaged) && !copy->node.loadHistory(history.substr(0, i));
  }
  check(refused && !copy->node.loadContacts(history), "mesh: damaged, truncated or wrong-type file refused");
}

static void testLoss() {
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  int muted = 1;
  ether.hears = [&](int from, int) { return from != 1 || muted-- <= 0; };  // first acknowledgement lost
  alice.node.send(toBob, "Tu m'entends ?");
  ether.run(60000);
  check(last(alice, toBob).state == State::Delivered && bob.node.messages(toAlice).size() == 1,
        "mesh: acknowledgement lost, new attempt, no duplicate");
  ether.hears = [](int, int) { return false; };
  const int before = ether.transmissions;
  alice.node.send(toBob, "Allô ?");
  ether.run(120000);
  check(last(alice, toBob).state == State::Failed && ether.transmissions == before + 3,
        "mesh: no answer, failure after three attempts");
  ether.hears = [](int, int) { return true; };
  check(alice.node.retry(last(alice, toBob).id) == Result::Ok, "mesh: a failed message can be resent");
  ether.run(20000);
  check(last(alice, toBob).state == State::Delivered, "mesh: resend delivered");

  // A quarter of the packets lost.
  uint8_t dice;
  ether.hears = [&](int, int) { return alice.random(&dice, 1), dice >= 64; };
  int delivered = 0;
  const size_t seen = bob.node.messages(toAlice).size();
  for (int i = 0; i < 30; i++) {
    alice.node.send(toBob, ("n° " + std::to_string(i)).c_str());
    ether.run(60000);
    delivered += last(alice, toBob).state == State::Delivered;
  }
  printf("       25 %% loss: %d messages delivered out of 30, %d received\n", delivered,
         static_cast<int>(bob.node.messages(toAlice).size() - seen));
  check(delivered >= 24, "mesh: copes with a quarter of the packets lost");
  ether.hears = [](int, int) { return true; };
}

static void testRelay() {
  Device alice("Alice"), bob("Bob");
  Relay relay;
  ether.hears = [](int from, int to) { return from == 2 || to == 2; };  // Alice and Bob out of range
  alice.node.announce();
  ether.run(20000);
  bob.node.announce();
  ether.run(20000);
  const Id toBob = conversationNamed(alice.node, "Bob"), toAlice = conversationNamed(bob.node, "Alice");
  alice.node.send(toBob, "par le relais");
  ether.run(40000);
  check(last(alice, toBob).state == State::Delivered, "mesh: delivered through a repeater");
  size_t before = relay.sentAt.size();
  alice.node.send(toBob, "chemin direct");
  ether.run(40000);
  check(last(alice, toBob).state == State::Delivered && relay.sentAt.size() == before + 2,
        "mesh: path learned, a single repeater each way");
  relay.mesh().forward = false;  // the repeater goes away, Alice and Bob move closer
  ether.hears = [](int, int) { return true; };
  alice.node.send(toBob, "autre chemin");
  ether.run(90000);
  check(last(alice, toBob).state == State::Delivered && bob.node.messages(toAlice).size() == 3,
        "mesh: outdated path, the last attempt goes back to flooding");
}

static void testRegion() {
  Device alice("Alice"), bob("Bob");
  Relay near, far;
  ether.hears = [](int from, int to) {  // Alice - near - far - Bob
    static constexpr int kPlace[] = {0, 3, 1, 2};
    return abs(kPlace[from] - kPlace[to]) == 1;
  };
  const auto reply = [&](const char *text) {
    alice.node.send(conversationNamed(alice.node, "Bob"), text);
    ether.run(120000);
    return last(alice, conversationNamed(alice.node, "Bob")).state;
  };
  const auto header = [](Device &d) { return d.lastSent[0] & PH_ROUTE_MASK; };
  check(alice.node.status().region == Region::None, "mesh: no region by default");

  // The far repeater stops what has no region after one hop.
  far.mesh().unscopedHops = 1;
  alice.node.announce();
  bob.node.announce();
  ether.run(60000);
  check(!conversationNamed(bob.node, "Alice") && header(alice) == ROUTE_TYPE_FLOOD, "mesh: without a region, stopped");
  alice.node.setRegion(Region::France);
  bob.node.setRegion(Region::France);
  ether.run(60000);
  alice.node.announce();
  bob.node.announce();
  ether.run(60000);
  check(conversationNamed(bob.node, "Alice") && conversationNamed(alice.node, "Bob") &&
            header(alice) == ROUTE_TYPE_TRANSPORT_FLOOD,
        "mesh: with the region, passed on by both repeaters");
  check(alice.node.reception().repeats == 1, "mesh: with the region, our packet heard again");
  check(reply("avec la région") == State::Delivered, "mesh: delivered with the region");
  const size_t before = near.sentAt.size() + far.sentAt.size();
  check(reply("chemin direct") == State::Delivered && header(alice) == ROUTE_TYPE_DIRECT &&
            near.sentAt.size() + far.sentAt.size() == before + 4,
        "mesh: way of two bytes per repeater learned and used");
  const Peer b = peerNamed(alice, "Bob");
  check(b.hops == 2 && alice.node.testCost(b.id) == airtimeMs(2 + 4 + 2 + 2 + 16),
        "mesh: cost of a test with a region");
  alice.node.testLink(b.id);
  ether.run(3000);
  check(alice.sentAt.back().second == alice.node.testCost(b.id), "mesh: the price said is the price paid");
  ether.run(60000);
  check(alice.node.testLink(peerNamed(alice, "Bob").id) == Result::Ok, "mesh: the next test can start");
  ether.run(60000);

  // A neighbor without a region is understood, and answered.
  bob.node.setRegion(Region::None);
  far.mesh().unscopedHops = 64;
  bob.node.send(conversationNamed(bob.node, "Alice"), "sans région");
  ether.run(120000);
  check(!strcmp(last(alice, conversationNamed(alice.node, "Bob")).text, "sans région"),
        "mesh: messages without a region still received");

  // Repeaters that do not know the region: nothing gets through, and it is said.
  near.mesh().knowsFrance = false;
  const Id publicId = conversationNamed(alice.node, "Public");
  alice.node.send(publicId, "personne ?");
  ether.run(60000);
  check(last(alice, publicId).state == State::Sent && !last(alice, publicId).repeats,
        "mesh: region unknown to the repeater, message not repeated");
  alice.node.setRegion(Region::None);
  alice.node.send(publicId, "et comme ça ?");
  ether.run(60000);
  check(last(alice, publicId).repeats == 1, "mesh: back to no region, repeated again");

  alice.node.setRegion(Region::France);
  Device copy("", false);
  check(copy.node.loadSettings(alice.node.saveSettings()) && copy.node.status().region == Region::France,
        "mesh: region kept after a restart");
  ether.hears = [](int, int) { return true; };
}

static void testLimits() {
  Device alice("Alice"), bob("Bob"), mute("Muet", false);
  Relay stranger;
  stranger.mesh().forward = false;
  meet(alice, bob);
  const Id publicId = conversationNamed(mute.node, "Public"), toBob = conversationNamed(alice.node, "Bob");
  check(mute.node.send(publicId, "x") == Result::Forbidden && mute.node.announce() == Result::Forbidden,
        "mesh: transmission refused without consent");

  // Bob knows the mute device (briefly allowed to transmit) and writes to it.
  mute.node.setTransmit(true);
  mute.node.announce();
  ether.run(5000);
  mute.node.setTransmit(false);
  mute.sentAt.clear();
  bob.node.send(conversationNamed(bob.node, "Muet"), "accuse réception !");
  ether.run(60000);
  check(!strcmp(last(mute, conversationNamed(mute.node, "Bob")).text, "accuse réception !") && mute.sentAt.empty() &&
            !mute.node.busy(),
        "mesh: without consent, message read but no acknowledgement");
  mute.node.setTransmit(true);
  ether.run(60000);
  check(mute.sentAt.empty(), "mesh: nothing old goes out when consent is given");
  mute.node.setTransmit(false);

  check(alice.node.announce() == Result::Ok && alice.node.announce() == Result::TooSoon,
        "mesh: no two announcements within the same minute");
  ether.run(5000);

  // Alice writes nonstop: the busiest hour must stay under 10%.
  const std::string text(alice.node.maxText(publicId), 'a');
  bool spent = false;
  for (int i = 0; i < 3 * 3600; i++) {
    spent |= alice.node.send(publicId, text.c_str()) == Result::AirtimeSpent;
    ether.run(1000);
  }
  printf("       busiest hour: %u ms transmitted, limit %u\n", busiestHour(alice), kAirtimeLimitMs);
  check(spent && busiestHour(alice) <= kAirtimeLimitMs && busiestHour(alice) > kAirtimeLimitMs * 9 / 10,
        "mesh: 10% of the time at most, over any sliding hour");

  // Chatty Bob keeps making Alice acknowledge: he cannot take all her airtime.
  ether.run(2 * kHourMs);
  alice.sentAt.clear();
  Device chatter("Bavard");
  chatter.node.announce();
  ether.run(5000);
  alice.node.announce();
  ether.run(5000);
  const Id toAlice = conversationNamed(chatter.node, "Alice");
  uint32_t acks = 0;
  for (int hour = 0; hour < 2; hour++) {
    for (int i = 0; i < 900; i++) {
      chatter.node.send(toAlice, std::to_string(i).c_str());
      ether.run(4000);
    }
  }
  acks = busiestHour(alice);
  printf("       acknowledgements in the busiest hour: %u ms\n", acks);
  check(acks <= kAirtimeLimitMs / 2 + 5000 && alice.node.send(toBob, "à moi") == Result::Ok,
        "mesh: acknowledgements leave half of the airtime to the user");
  ether.run(5000);

  Airtime airtime;
  uint32_t clock = UINT32_MAX - 30 * 60 * 1000;  // the counter wraps to zero in half an hour
  for (int i = 0; i < 60; i++) airtime.add(clock += 60000, 1000);
  check(airtime.used(clock) == 60000 && airtime.used(clock + 62 * 60000) == 0,
        "mesh: correct count when millis() wraps to zero");
}

static std::string raw(const mesh::Packet *packet) {
  uint8_t bytes[256];
  const int n = packet->writeTo(bytes);
  return std::string(reinterpret_cast<const char *>(bytes), n);
}

// Passes a crafted packet through, without waiting for its airtime.
static void inject(Device &to, Relay &from, mesh::Packet *packet) {
  packet->header |= ROUTE_TYPE_FLOOD;
  to.inbox.push(raw(packet));
  from.mesh().releasePacket(packet);
  ether.run(1);
}

static void testHostile() {
  Device alice("Alice"), bob("Bob");
  Relay evil;
  evil.mesh().forward = false;
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob"), publicId = conversationNamed(alice.node, "Public");
  alice.node.send(toBob, "à garder");
  ether.run(10000);

  char out[24];
  clean(out, sizeof out,
        "a\xFF\xFE\xC3(\xED\xA0\x80"
        "b\n\tc\xE2\x80\xAE"
        "d\xC0\x80\xE2\x82");
  check(!strcmp(out, "a?(?b  cd?"), "mesh: invalid bytes, line breaks and invisible characters neutralized");
  clean(out, 6, "ééé");
  check(!strcmp(out, "éé"), "mesh: cut between two characters");

  mesh::GroupChannel channel = {};
  static const uint8_t kPublic[] = {0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
                                    0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72};
  memcpy(channel.secret, kPublic, 16);
  mesh::Utils::sha256(channel.hash, 1, channel.secret, 16);
  const auto post = [&](uint32_t time, const std::string &text) {
    std::string data(reinterpret_cast<const char *>(&time), 4);
    data += '\0';
    data += text;
    inject(alice, evil,
           evil.mesh().createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel,
                                           reinterpret_cast<const uint8_t *>(data.data()), data.size()));
  };
  post(1, "\xFF\xFF: \xF0\x9F\x91\x8D ok\xFF");
  check(!strcmp(last(alice, publicId).author, "?") && !strcmp(last(alice, publicId).text, "\xF0\x9F\x91\x8D ok?"),
        "mesh: invalid UTF-8 cleaned in a channel");
  const size_t count = alice.node.messages(publicId).size();
  post(2, "");
  post(3, "x: \n\n\n");
  check(alice.node.messages(publicId).size() == count, "mesh: empty message ignored");
  post(4, std::string(160, 'w'));
  check(strlen(last(alice, publicId).text) == 160, "mesh: text without an author accepted");
  // An acknowledgement proves something for a private message only.
  alice.node.send(publicId, "à tous");
  ether.run(5000);
  inject(alice, evil, evil.mesh().createAck(0));
  check(last(alice, publicId).state == State::Sent, "mesh: a channel message is never \"delivered\"");
  for (int i = 0; i < 1000; i++) post(100 + i, "Spam: " + std::to_string(i));
  check(alice.node.messages(toBob).size() == 1 && alice.node.messages(publicId).size() == 199,
        "mesh: 1000 messages on Public do not erase the private conversation");

  for (int i = 0; i < 400; i++) {
    mesh::LocalIdentity fake(&evil);
    uint8_t data[MAX_ADVERT_DATA_SIZE];
    const std::string name = "Faux " + std::to_string(i) + "\xFF";
    inject(alice, evil,
           evil.mesh().createAdvert(fake, data, AdvertDataBuilder(ADV_TYPE_CHAT, name.c_str()).encodeTo(data)));
  }
  check(alice.node.status().contacts == 100 && conversationNamed(alice.node, "Bob") == toBob,
        "mesh: 400 fake contacts, at most 100 kept, including the ones written to");
  mesh::LocalIdentity repeater(&evil);
  uint8_t data[MAX_ADVERT_DATA_SIZE];
  inject(alice, evil,
         evil.mesh().createAdvert(repeater, data, AdvertDataBuilder(ADV_TYPE_REPEATER, "Relais").encodeTo(data)));
  check(!conversationNamed(alice.node, "Relais"), "mesh: repeaters do not clutter the contacts");
  check(alice.node.peers().size() == 100 && !strcmp(alice.node.peers()[0].name, "Relais"),
        "mesh: 400 fake people, at most 100 devices kept");
  for (int i = 0; i < 300; i++) {
    mesh::LocalIdentity fake(&evil);
    inject(alice, evil,
           evil.mesh().createAdvert(fake, data, AdvertDataBuilder(ADV_TYPE_CHAT, "Encore").encodeTo(data)));
  }
  check(alice.node.peers().back().kind == Kind::Repeater, "mesh: fake people do not push the repeaters out");
  mesh::Packet *forged =
      evil.mesh().createAdvert(repeater, data, AdvertDataBuilder(ADV_TYPE_CHAT, "Usurpateur").encodeTo(data));
  forged->payload[40] ^= 1;
  inject(alice, evil, forged);
  check(!conversationNamed(alice.node, "Usurpateur"), "mesh: announcement with a forged signature refused");

  // A known contact sends a path longer than its data.
  meet(alice, bob);
  {
    mesh::LocalIdentity cheat(&evil);
    inject(alice, evil,
           evil.mesh().createAdvert(cheat, data, AdvertDataBuilder(ADV_TYPE_CHAT, "Tricheur").encodeTo(data)));
    check(conversationNamed(alice.node, "Tricheur"), "mesh: cheater added");
    uint8_t secret[PUB_KEY_SIZE], key[PUB_KEY_SIZE];
    const std::string identity = alice.node.saveIdentity();
    mesh::LocalIdentity self;
    self.readFrom(reinterpret_cast<const uint8_t *>(identity.data()) + 4, PRV_KEY_SIZE);
    memcpy(key, self.pub_key, sizeof key);
    cheat.calcSharedSecret(secret, key);
    evil.mesh().self_id = cheat;
    for (int length = 1; length < 40; length++) {
      for (const uint8_t path : {0x3F, 0x40, 0x5F, 0x95, 0xC1, 0xFF}) {
        uint8_t body[64];
        evil.random(body, sizeof body);
        body[0] = path;
        mesh::Packet *packet =
            evil.mesh().createDatagram(PAYLOAD_TYPE_TXT_MSG, mesh::Identity(key), secret, body, length);
        packet->header = PAYLOAD_TYPE_PATH << PH_TYPE_SHIFT;
        inject(alice, evil, packet);
      }
    }
  }

  ether.run(60000);  // lets the answers to the cheater go out

  // Noise, then real packets damaged or truncated.
  mesh::Packet *model = evil.mesh().createGroupDatagram(PAYLOAD_TYPE_GRP_TXT, channel,
                                                        reinterpret_cast<const uint8_t *>("abcd\0x: y"), 9);
  model->header |= ROUTE_TYPE_FLOOD;
  const std::string valid = raw(model);
  evil.mesh().releasePacket(model);
  for (int i = 0; i < 200000; i++) {
    uint8_t dice[4];
    evil.random(dice, sizeof dice);
    std::string packet = valid;
    if (i % 2) {
      packet.resize(1 + dice[0] % 255);
      evil.random(reinterpret_cast<uint8_t *>(&packet[0]), packet.size());
    } else {
      packet[dice[0] % packet.size()] ^= dice[1];
      packet.resize(1 + dice[2] % packet.size());
    }
    alice.inbox.push(packet);
    ether.run(i % 50 == 0);
  }
  ether.run(60000);
  alice.sentAt.clear();
  check(alice.inbox.empty() && !alice.node.busy(), "mesh: 200,000 random or damaged packets without harm");
  const size_t before = alice.node.messages(toBob).size();
  alice.node.send(toBob, "toujours là");
  ether.run(60000);
  check(alice.node.messages(toBob).size() == before + 1 && last(alice, toBob).state == State::Delivered,
        "mesh: still works afterwards");
}

static void testPeers() {
  Device alice("Alice");
  Relay near, far;
  ether.hears = [](int from, int to) { return abs(from - to) == 1; };  // Alice - near - far
  near.mesh().sendFlood(near.advert("Near", ADV_TYPE_REPEATER, 45.9, 6.87));
  ether.run(5000);
  far.mesh().sendFlood(far.advert("Far"));
  ether.run(5000);
  Peer n = peerNamed(alice, "Near"), f = peerNamed(alice, "Far");
  check(n.kind == Kind::Repeater && n.hops == 0 && n.rssi == -92 && n.snr == 8.5f &&
            n.at == ether.epoch + ether.now / 1000 - 9,
        "mesh: repeater heard, with its signal");
  check(n.hasPosition && fabs(n.latitude - 45.9) < 1e-5 && fabs(n.longitude - 6.87) < 1e-5 && !f.hasPosition,
        "mesh: position announced, or none");
  check(f.hops == 1 && alice.node.conversations().size() == 1,
        "mesh: another one through a repeater, no contact added");
  Reception r = alice.node.reception();
  check(r.heardLately && r.repeaters == 1 && r.rssi == -92 && r.noise == -111 && !r.announced,
        "mesh: only one repeater is heard directly");

  // Announcement and channel: the proof is our own packet heard again.
  check(alice.node.announce() == Result::Ok && alice.node.reception().announcement == State::Pending,
        "mesh: announcement queued");
  ether.run(8000);
  r = alice.node.reception();
  check(r.announcement == State::Sent && r.announcedAt && r.repeats == 1, "mesh: announcement sent, repeated by one");
  const Id publicId = conversationNamed(alice.node, "Public");
  alice.node.send(publicId, "Il y a quelqu'un ?");
  ether.run(8000);
  Message m = last(alice, publicId);
  check(m.state == State::Sent && m.aired && m.repeats == 1, "mesh: channel message, heard repeated by one");
  near.mesh().forward = false;
  alice.node.send(publicId, "Et maintenant ?");
  ether.run(8000);
  check(last(alice, publicId).state == State::Sent && !last(alice, publicId).repeats,
        "mesh: nobody repeats, nothing is claimed");
  near.mesh().forward = true;

  // Link tests.
  const size_t before = alice.sentAt.size();
  const uint32_t cost = alice.node.testCost(n.id);
  near.snr = 3;  // how it hears the others
  check(cost && alice.node.testLink(n.id) == Result::Ok && alice.node.testLink(n.id) == Result::Busy,
        "mesh: link test started, one at a time");
  ether.run(10000);
  n = peerNamed(alice, "Near");
  check(alice.node.test().state == Test::Answered && n.snrThere == 3 && n.snrBack == 8.5f && n.testedAt,
        "mesh: the repeater answers, both signals known");
  check(alice.sentAt.size() == before + 1 && alice.sentAt.back().second == cost, "mesh: one packet, at the price said");
  far.snr = -4;
  check(alice.node.testLink(f.id) == Result::Ok, "mesh: test through a repeater");
  ether.run(20000);
  f = peerNamed(alice, "Far");
  check(alice.node.test().state == Test::Answered && f.snrThere == -4 && f.snrBack == 3 && f.hops == 1,
        "mesh: the weakest hop of each way");
  ether.hears = [](int, int) { return true; };  // Far comes closer
  far.mesh().sendFlood(far.advert("Far"));
  ether.run(5000);
  f = peerNamed(alice, "Far");
  check(f.hops == 0 && f.testHops == 1, "mesh: heard directly since, the test keeps its way");
  ether.hears = [](int from, int to) { return abs(from - to) == 1; };
  far.mesh().sendFlood(far.advert("Far"));
  ether.run(5000);
  f = peerNamed(alice, "Far");
  far.mesh().forward = false;
  alice.node.testLink(f.id);
  ether.run(30000);
  check(alice.node.test().state == Test::Silent && !alice.node.busy() && peerNamed(alice, "Far").testedAt == f.testedAt,
        "mesh: no answer, the last proof is kept");

  // Search: only what is within direct range.
  far.mesh().forward = true;
  Relay sensor;
  sensor.mesh().kind = ADV_TYPE_SENSOR;
  ether.hears = [](int from, int to) { return abs(from - to) == 1 || from + to == 3; };  // Alice also hears the sensor
  check(alice.node.search() == Result::Ok, "mesh: search started");
  ether.run(15000);
  check(alice.node.test().state == Test::Answered && alice.node.test().found == 2,
        "mesh: two devices answer the search");
  check(alice.node.search() == Result::TooSoon,
        "mesh: no search every ten seconds, the repeaters would stop answering");
  ether.run(15000);
  check(alice.node.search() == Result::Ok, "mesh: a new search after half a minute");
  ether.run(15000);
  const Peer unnamed = alice.node.peers()[0].name[0] ? alice.node.peers()[1] : alice.node.peers()[0];
  check(!unnamed.name[0] && unnamed.kind == Kind::Sensor && unnamed.snrThere == 8.5f,
        "mesh: a device never announced is listed without a name");

  // People: they only answer if their device was set so.
  Relay carol;
  carol.mesh().forward = false;
  ether.hears = [](int from, int to) { return from + to == 4; };  // Alice and Carol
  carol.mesh().sendFlood(carol.advert("Carol", ADV_TYPE_CHAT));
  ether.run(5000);
  const Id toCarol = conversationNamed(alice.node, "Carol");
  check(toCarol && alice.node.testLink(toCarol) == Result::Ok, "mesh: test of a person");
  ether.run(20000);
  check(alice.node.test().state == Test::Silent, "mesh: no answer by default");
  const std::string identity = alice.node.saveIdentity();
  mesh::LocalIdentity self;
  self.readFrom(reinterpret_cast<const uint8_t *>(identity.data()) + 4, PRV_KEY_SIZE);
  carol.mesh().friendKey = &self;
  check(alice.node.testLink(toCarol) == Result::TooSoon, "mesh: no test relayed by everyone every ten seconds");
  ether.run(10000);
  const size_t sentBefore = alice.sentAt.size();
  alice.node.testLink(toCarol);
  ether.run(20000);
  const Peer c = peerNamed(alice, "Carol");
  check(alice.node.test().state == Test::Answered && c.snrThere == kUnknownSnr && c.snrBack == 8.5f && c.hops == 0 &&
            alice.sentAt.size() == sentBefore + 1,
        "mesh: a person allowed to answers, one packet on our side");

  // Read only.
  alice.node.testLink(n.id);
  alice.node.setTransmit(false);
  check(alice.node.test().state == Test::NotSent && alice.node.testLink(n.id) == Result::Forbidden &&
            alice.node.search() == Result::Forbidden,
        "mesh: no test without consent");
  ether.run(5000);
  check(alice.sentAt.size() == sentBefore + 1, "mesh: nothing was transmitted");
  alice.node.setTransmit(true);
  alice.node.announce();
  alice.node.setTransmit(false);
  check(alice.node.reception().announcement == State::Failed, "mesh: announcement cancelled with the transmission");
  alice.node.setTransmit(true);

  // An old announcement sent again, and an impossible position.
  mesh::Packet *old = near.advert("Near");
  const uint32_t at = peerNamed(alice, "Near").at;
  ether.run(60000);
  near.mesh().sendFlood(near.advert("Near", ADV_TYPE_REPEATER, 1500, 2000));
  ether.hears = [](int, int) { return true; };
  ether.run(10000);
  check(peerNamed(alice, "Near").at > at && !peerNamed(alice, "Near").hasPosition, "mesh: impossible position ignored");
  near.mesh().sendFlood(near.advert("Near", ADV_TYPE_REPEATER, INT32_MIN / 1e6, 5));
  ether.run(10000);
  check(!peerNamed(alice, "Near").hasPosition, "mesh: lowest number as a latitude ignored");
  const uint32_t recent = peerNamed(alice, "Near").at;
  ether.run(60000);
  inject(alice, near, old);
  check(peerNamed(alice, "Near").at == recent, "mesh: an old announcement sent again proves nothing");

  // Answers nobody asked for, damaged ones, floods of answers.
  const size_t known = alice.node.peers().size();
  for (int length = 1; length < 60; length++) {
    uint8_t data[64];
    near.random(data, sizeof data);
    data[0] = 0x92;
    mesh::Packet *packet = near.mesh().createControlData(data, length);
    packet->header |= ROUTE_TYPE_DIRECT;
    alice.inbox.push(raw(packet));
    packet->header = PAYLOAD_TYPE_TRACE << PH_TYPE_SHIFT | ROUTE_TYPE_DIRECT;
    alice.inbox.push(raw(packet));
    near.mesh().releasePacket(packet);
    ether.run(1);
  }
  check(alice.node.peers().size() == known, "mesh: answers without a question ignored");
  ether.hears = [](int, int) { return false; };
  alice.node.search();
  ether.run(2000);
  check(alice.node.test().state == Test::Waiting, "mesh: search waiting");
  check(!alice.outgoing.size() && alice.lastSent.size() == 8, "mesh: search of 8 bytes");
  for (int i = 0; i < 400; i++) {
    uint8_t data[6 + PUB_KEY_SIZE];
    near.random(data, sizeof data);
    data[0] = 0x92;
    memcpy(&data[2], alice.lastSent.data() + 4, 4);
    mesh::Packet *packet = near.mesh().createControlData(data, sizeof data);
    packet->header |= ROUTE_TYPE_DIRECT;
    alice.inbox.push(raw(packet));
    near.mesh().releasePacket(packet);
    ether.run(1);
  }
  check(alice.node.test().found == 16 && alice.node.peers().size() == known + 16,
        "mesh: at most 16 answers per search");
  ether.run(60000);
  ether.hears = [](int, int) { return true; };

  // Forgotten, heard again, written to.
  alice.node.setDraft(toCarol, "à finir");
  alice.node.forget(toCarol);
  check(!peerNamed(alice, "Carol").id && alice.node.draft(toCarol).empty(),
        "mesh: forgetting removes the person and the draft");
  carol.mesh().sendFlood(carol.advert("Carol", ADV_TYPE_CHAT));
  ether.run(5000);
  check(alice.node.addContact(toCarol) == Result::Ok && alice.node.addContact(n.id) == Result::Unknown,
        "mesh: a person can become a contact, not a repeater");

  const std::string peers = alice.node.savePeers();
  auto copy = std::make_unique<Device>("", false);
  check(copy->node.loadPeers(peers) && copy->node.peers().size() == alice.node.peers().size() &&
            peerNamed(*copy, "Far").snrThere == -4 && copy->node.savePeers() == peers,
        "mesh: devices heard restored after a restart");
  check(!copy->node.loadPeers(peers.substr(0, 200)), "mesh: damaged list of devices refused");
}

static void testDrafts() {
  Device alice("Alice", false), copy("", false);
  for (int i = 1; i <= 10; i++) alice.node.setDraft(i, "brouillon " + std::to_string(i));
  check(alice.node.draft(2).empty() && alice.node.draft(3) == "brouillon 3" && alice.node.draft(10) == "brouillon 10",
        "mesh: eight drafts kept, the last ones");
  alice.node.setDraft(3, "corrigé");
  alice.node.setDraft(4, "");
  const std::string saved = alice.node.saveDrafts();
  check(copy.node.loadDrafts(saved) && copy.node.draft(3) == "corrigé" && copy.node.draft(4).empty(),
        "mesh: drafts restored after a restart");
  check(!copy.node.loadDrafts(saved.substr(1)) && !copy.node.loadDrafts("") && copy.node.draft(3) == "corrigé",
        "mesh: damaged drafts refused");
  alice.node.draftsDirty = false;
  alice.node.setDraft(3, "corrigé");
  check(!alice.node.draftsDirty, "mesh: an unchanged draft is not written again");
}

// Files written by the first published version. The second contact had become a repeater: that version could no longer
// read the ones after it.
static void testOldFiles() {
  Device yo("", false);
  check(yo.node.loadIdentity(fixture("mesh_identity.v1")) && yo.node.loadSettings(fixture("mesh_settings.v1")) &&
            yo.node.loadContacts(fixture("mesh_contacts.v1")) && yo.node.loadHistory(fixture("mesh_history.v1")),
        "mesh: files of the first version read");
  check(yo.node.status().region == Region::None && yo.node.status().powerDbm == kDefaultPower,
        "mesh: no region in the settings of the first version");
  yo.node.loadPeers("");
  yo.node.begin();
  const Status s = yo.node.status();
  check(!strcmp(s.key, "16F4905FEFD46C14") && !strcmp(s.name, "Yo") && s.contacts == 3 && yo.node.unread() == 1,
        "mesh: same key, same name, no contact lost");
  const std::vector<Message> alice = yo.node.messages(conversationNamed(yo.node, "Alice"));
  check(alice.size() == 2 && alice[0].state == State::Delivered && alice[1].state == State::Failed &&
            !strcmp(alice[1].text, "perdu") && !alice[1].repeats,
        "mesh: same messages, same states");
  check(yo.node.peers().size() == 3 && peerNamed(yo, "Hugo Lefèvre").at &&
            peerNamed(yo, "Alice").kind == Kind::Person && peerNamed(yo, "Turncoat").kind == Kind::Repeater,
        "mesh: the contacts start the list of devices");
  check(yo.node.lastSender() == "Hugo Lefèvre", "mesh: sender of the last unread message");
}

static void testClock() {
  const uint32_t epoch = ether.epoch;
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const std::string identity = bob.node.saveIdentity(), contacts = bob.node.saveContacts();
  ether.epoch = 0;  // Bob restarts, clock battery empty
  Device again("Bob");
  again.node.loadIdentity(identity);
  again.node.loadContacts(contacts);
  again.node.setName("Bob 2");
  again.node.begin();
  again.node.announce();
  ether.run(5000);
  check(conversationNamed(alice.node, "Bob 2"), "mesh: time unknown, the others still accept the announcement");
  again.node.send(conversationNamed(again.node, "Alice"), "quelle heure est-il ?");
  ether.run(5000);
  const Message m = last(again, conversationNamed(again.node, "Alice"));
  check(m.at == 0 && m.state == State::Delivered, "mesh: time unknown, message delivered and undated");
  ether.epoch = epoch;
}

// millis() is a 32-bit counter: a deadline 25 days old must not look like it is in the future.
static void testSilence() {
  const auto start = ether.now;
  Device alice("Alice"), bob("Bob");
  meet(alice, bob);
  const Id toBob = conversationNamed(alice.node, "Bob");
  for (int hour = 0; hour < 26 * 24; hour++) {
    ether.now += kHourMs - 50;
    ether.run(50);
  }
  alice.node.send(toBob, "toujours là ?");
  ether.run(60000);
  check(last(alice, toBob).state == State::Delivered, "mesh: still transmits after 26 days of silence");
  ether.now = start;  // the other tests did not live through these 26 days
}

void testMeshProtocol() {
  const std::vector<Station *> others = std::move(ether.stations);  // the simulator's device does not take part
  ether.stations.clear();
  testExchange();
  testLoss();
  ether.hears = [](int, int) { return true; };
  testOldFiles();
  testDrafts();
  testPeers();
  testRegion();
  testRelay();
  testLimits();
  ether.hears = [](int, int) { return true; };
  testHostile();
  testClock();
  testSilence();
  ether.stations = others;
}
