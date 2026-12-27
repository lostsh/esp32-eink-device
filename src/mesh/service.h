// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// MeshCore messaging as seen by the apps. On the board: src/hal/mesh_service.cpp; on PC:
// sim/mesh_sim.cpp. Both rely on Node (node.h), which contains the whole protocol.
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace messaging {

constexpr size_t kNameSize = 32;   // including the final zero, protocol limit
constexpr size_t kTextSize = 161;  // same

using Id = uint64_t;  // conversation: a channel or a contact

enum class Consent : uint8_t { Unasked, Refused, Granted };  // right to transmit
enum class State : uint8_t { Received, Pending, Sent, Delivered, Failed };
enum class Result : uint8_t { Ok, NoRadio, Forbidden, AirtimeSpent, TooSoon, TooLong, Unknown, Full, Busy };

// Label put on what we send through all the repeaters. Many French repeaters soon stop what has none.
enum class Region : uint8_t { None, France };

struct Conversation {
  Id id;
  bool channel;
  char key[5];  // start of the public key, tells two identical names apart; empty for a channel
  uint16_t unread;
  uint32_t at;  // time of the last message, 0 if unknown or if there is none
  char name[kNameSize];
  bool draft;        // a message was started: `preview` is its text
  char preview[72];  // start of the last message, empty if there is none
};

struct Message {
  uint32_t id;  // grows with time
  State state;
  bool unread;
  bool aired;              // ours: transmitted at least once, so Failed means that nobody confirmed
  uint8_t repeats;         // ours: repeaters heard passing it on; there may be more
  uint32_t at;             // 0 if the time was unknown
  char author[kNameSize];  // channels only; announced by the sender, cannot be verified
  char text[kTextSize];
};

struct Status {
  bool radio;
  Consent consent;
  int powerDbm;
  Region region;
  uint32_t airtimeMs;       // transmitted in the last hour
  uint32_t airtimeLimitMs;  // legal maximum over one hour
  int contacts;
  char name[kNameSize];
  char key[17];  // start of the public key, in hexadecimal
};

enum class Kind : uint8_t { Unknown, Person, Repeater, Room, Sensor };  // same values as MeshCore

constexpr float kUnknownSnr = -100;

// Any device heard, contact or not. MeshCore has no "online" status: only dated proofs that it was heard.
struct Peer {
  Id id;  // for a person, also the conversation
  Kind kind;
  char key[17];
  char name[kNameSize];  // announced, cannot be verified; empty if it only answered a search
  uint32_t at;           // last heard, 0 if the time was unknown
  // Last packet whose way here is known. Through repeaters, the signal is the one of the last repeater.
  int hops;  // repeaters on the way, -1 if unknown
  int rssi;  // dBm, 0 if unknown
  float snr;
  bool hasPosition;
  double latitude, longitude;  // announced
  // Last link test with an answer. Through repeaters: the weakest hop of each way.
  uint32_t testedAt;        // 0: never, or time unknown
  int testHops;             // repeaters on the way at that time
  float snrThere, snrBack;  // kUnknownSnr if the test does not tell
};

// Test of a link, or search for the devices around: one at a time, one packet each.
struct Test {
  enum State : uint8_t { None, Queued, Waiting, Answered, Silent, NotSent };
  State state;
  Id peer;      // 0: search
  uint32_t at;  // transmission, 0 if the time was unknown
  int found;    // search: devices that answered
};

// Reception, for a diagnosis.
struct Reception {
  bool heard, heardLately;  // any packet since the start, in the last hour
  uint32_t at;              // last packet, 0 if the time was unknown
  int repeaters;            // heard directly in the last hour
  int rssi;                 // the strongest of them
  float snr;
  int noise;  // dBm, 0 if unknown
  // Our last announcement since the start.
  bool announced;
  State announcement;
  uint32_t announcedAt;
  uint8_t repeats;
};

void begin();
// Call in loop(): this is where the files are written. A flash write freezes both cores and
// would spoil an e-ink refresh done at the same moment by another task.
void update();
void flush();  // writes whatever is pending right away, before a power-off

uint32_t revision();  // changes whenever a message, contact, channel or setting changes
int unread();         // total unread; very cheap

Status status();
std::vector<Conversation> conversations();                   // channels and contacts, recent activity first
std::vector<Message> messages(Id conversation);              // oldest to most recent
void markRead(Id conversation, uint32_t last = UINT32_MAX);  // up to this message
// Who sent the most recent unread message ("Alice", "Hugo in #hikes"), empty if everything was read.
std::string lastSender();
// Message started and not sent. Kept across restarts.
std::string draft(Id conversation);
void setDraft(Id conversation, const std::string &text);  // empty: deleted

std::vector<Peer> peers();  // last heard first
Reception reception();      // listens to the noise for 10 ms: only for the page that shows it
Test test();
uint32_t testCost(Id peer);  // airtime of our packet in ms, 0 if no test is possible; peer 0: search
Result testLink(Id peer);
Result search();             // asks the repeaters and sensors within direct range to answer
Result addContact(Id peer);  // a person heard, to write to them

size_t maxText(Id conversation);  // in UTF-8 bytes
Result send(Id conversation, const char *text);
Result retry(uint32_t message);  // a failed message
Result announce();
Result joinChannel(const char *name);  // open channel "#name"
void forget(Id conversation);          // deletes the contact or channel, its messages and its draft

bool setName(const char *name);  // false if empty
void setTransmit(bool allowed);
void setPower(int dbm);
void setRegion(Region region);

const char *describe(Result result);

}  // namespace messaging
