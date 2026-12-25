// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
// What frames transmission: legal airtime, user consent, queue.
#include "node.h"

namespace messaging {

static constexpr uint32_t kMinuteMs = 60 * 1000;

void Airtime::advance(uint32_t now) {
  for (int i = 0; now - start_ >= kMinuteMs; i++) {
    if (i == 61) {  // everything has expired
      start_ = now;
      return;
    }
    start_ += kMinuteMs;
    index_ = (index_ + 1) % 61;
    minutes_[index_] = 0;
  }
}

void Airtime::add(uint32_t now, uint32_t ms) {
  advance(now);
  minutes_[index_] += ms;
}

uint32_t Airtime::used(uint32_t now) {
  advance(now);
  uint32_t total = 0;
  for (const uint32_t ms : minutes_) total += ms;
  return total;
}

bool Gate::startSendRaw(const uint8_t *bytes, int length) {
  const uint32_t ms = airtimeMs(length);
  if (!allowed || used() + ms > kAirtimeLimitMs) return false;
  charge(ms);
  sending_ = radio_.startSendRaw(bytes, length);
  return sending_;
}

void Gate::onSendFinished() {
  radio_.onSendFinished();
  sending_ = false;
}

PacketPool::Slot *PacketPool::slotOf(mesh::Packet *packet) {
  for (Slot &slot : slots_)
    if (&slot.packet == packet) return &slot;
  return nullptr;
}

int PacketPool::count(Use use) const {
  int n = 0;
  for (const Slot &slot : slots_) n += slot.use == use;
  return n;
}

mesh::Packet *PacketPool::take(Use use, uint32_t now) {
  Slot *best = nullptr;
  for (Slot &slot : slots_) {
    if (slot.use != use || static_cast<int32_t>(slot.due - now) > 0) continue;
    if (!best || slot.priority < best->priority ||
        (slot.priority == best->priority && static_cast<int32_t>(slot.due - best->due) < 0))
      best = &slot;
  }
  if (!best) return nullptr;
  best->use = Held;
  return &best->packet;
}

mesh::Packet *PacketPool::allocNew() {
  for (Slot &slot : slots_) {
    if (slot.use != Free) continue;
    slot.use = Held;
    return &slot.packet;
  }
  return nullptr;
}

void PacketPool::free(mesh::Packet *packet) {
  if (Slot *slot = slotOf(packet)) slot->use = Free;
}

void PacketPool::queueOutbound(mesh::Packet *packet, uint8_t priority, uint32_t due) {
  const uint8_t type = packet->getPayloadType();
  const bool written = type == PAYLOAD_TYPE_TXT_MSG || type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_ADVERT;
  // Acknowledgements and paths are sent on request from others: they must not be able to
  // use up the user's airtime.
  if (!gate_.allowed || (!written && gate_.used() > kAirtimeLimitMs / 2)) return free(packet);
  Slot *slot = slotOf(packet);
  slot->use = Out;
  slot->priority = priority;
  slot->due = due;
}

void PacketPool::queueInbound(mesh::Packet *packet, uint32_t due) {
  Slot *slot = slotOf(packet);
  slot->use = In;
  slot->priority = 0;
  slot->due = due;
}

int PacketPool::getOutboundCount(uint32_t now) const {
  int n = 0;
  for (const Slot &slot : slots_) n += slot.use == Out && static_cast<int32_t>(slot.due - now) <= 0;
  return n;
}

uint32_t PacketPool::nextDue(uint32_t now) const {
  uint32_t next = UINT32_MAX;
  for (const Slot &slot : slots_) {
    if (slot.use != Out && slot.use != In) continue;
    const int32_t wait = static_cast<int32_t>(slot.due - now);
    if (wait <= 0) return 0;
    if (static_cast<uint32_t>(wait) < next) next = wait;
  }
  return next;
}

void PacketPool::dropOutbound() {
  for (Slot &slot : slots_)
    if (slot.use == Out) slot.use = Free;
}

}  // namespace messaging
