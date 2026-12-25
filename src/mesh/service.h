// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// MeshCore messaging as seen by the apps. On the board: src/hal/mesh_service.cpp; on PC:
// sim/mesh_sim.cpp. Both rely on Node (node.h), which contains the whole protocol.
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace messaging {

constexpr size_t kNameSize = 32;   // including the final zero, protocol limit
constexpr size_t kTextSize = 161;  // same

using Id = uint64_t;  // conversation: a channel or a contact

enum class Consent : uint8_t { Unasked, Refused, Granted };  // right to transmit
enum class State : uint8_t { Received, Pending, Sent, Delivered, Failed };
enum class Result : uint8_t { Ok, NoRadio, Forbidden, AirtimeSpent, TooSoon, TooLong, Unknown, Full };

struct Conversation {
  Id id;
  bool channel;
  char key[5];  // start of the public key, tells two identical names apart; empty for a channel
  uint16_t unread;
  uint32_t at;  // time of the last message, 0 if unknown or if there is none
  char name[kNameSize];
  char preview[72];  // start of the last message, empty if there is none
};

struct Message {
  uint32_t id;
  State state;
  uint32_t at;             // 0 if the time was unknown
  char author[kNameSize];  // channels only; announced by the sender, cannot be verified
  char text[kTextSize];
};

struct Status {
  bool radio;
  Consent consent;
  int powerDbm;
  uint32_t airtimeMs;       // transmitted in the last hour
  uint32_t airtimeLimitMs;  // legal maximum over one hour
  int contacts;
  char name[kNameSize];
  char key[17];  // start of the public key, in hexadecimal
};

void begin();
// Call in loop(): this is where the files are written. A flash write freezes both cores and
// would spoil an e-ink refresh done at the same moment by another task.
void update();
void flush();  // writes whatever is pending right away, before a power-off

uint32_t revision();  // changes whenever a message, contact, channel or setting changes
int unread();         // total unread; very cheap

Status status();
std::vector<Conversation> conversations();       // channels and contacts, recent activity first
std::vector<Message> messages(Id conversation);  // oldest to most recent
void markRead(Id conversation);

size_t maxText(Id conversation);  // in UTF-8 bytes
Result send(Id conversation, const char *text);
Result retry(uint32_t message);  // a failed message
Result announce();
Result joinChannel(const char *name);  // open channel "#name"
void forget(Id conversation);          // deletes the contact or channel, and its messages

bool setName(const char *name);  // false if empty
void setTransmit(bool allowed);
void setPower(int dbm);

const char *describe(Result result);

}  // namespace messaging
