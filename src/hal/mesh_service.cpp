// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mesh/service.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <lvgl.h>
#include <time.h>

extern "C" {
#include <bootloader_random.h>
}

#include <atomic>
#include <memory>
#include <new>
#include <optional>

#include "hal/hal.h"
#include "hal/mesh_power.h"
#include "hal/power.h"
#include "hal/radio.h"
#include "mesh/node.h"

namespace messaging {

static constexpr uint32_t kSaveDelayMs = 60 * 1000;  // limits flash wear
static constexpr uint32_t kPeersPeriodMs = 10 * 60 * 1000;
static constexpr uint32_t kQuietMs = 2000;  // no write while the user is typing
static constexpr uint32_t kPollMs = 500;    // catches up a lost interrupt
static constexpr uint32_t kAirtimeStepMs = 30 * 1000;
static constexpr char kContactsPath[] = "/contacts", kHistoryPath[] = "/history", kPeersPath[] = "/peers",
                      kDraftsPath[] = "/drafts";

class Millis : public mesh::MillisecondClock {
 public:
  unsigned long getMillis() override { return millis(); }
};

class HardwareRng : public mesh::RNG {
 public:
  void random(uint8_t *out, size_t size) override { esp_fill_random(out, size); }
};

// For the private key. With Wi-Fi off the chip's generator is only an algorithm: feed it
// the ADC noise, then mix in the noise of the LoRa receiver.
class KeyEntropy : public mesh::RNG {
 public:
  KeyEntropy() { bootloader_random_enable(); }
  ~KeyEntropy() { bootloader_random_disable(); }
  void random(uint8_t *out, size_t size) override {
    while (size) {
      uint8_t pool[96], digest[32];
      esp_fill_random(pool, 64);
      if (hal::status().radio) radio::noise(pool + 64, 32);
      mesh::Utils::sha256(digest, sizeof digest, pool, sizeof pool);
      const size_t n = min(size, sizeof digest);
      memcpy(out, digest, n);
      out += n;
      size -= n;
    }
  }
};

static SemaphoreHandle_t mutex;
static Node *node;  // in PSRAM; protected by `mutex`
static TaskHandle_t task;
static Preferences prefs;  // loop() task only, like LittleFS
static bool filesReady = false;

// Copies readable without waiting: loop() checks them on every pass.
static std::atomic<uint32_t> revisionCopy{0};
static std::atomic<int> unreadCopy{0};
static std::atomic<bool> working{false}, settingsWaiting{false}, peersWaiting{false};
static std::atomic<uint32_t> saveAt{0};  // 0: nothing to write
static std::atomic<uint8_t> airtimeStep{0};
static uint8_t savedStep = 0;
static uint32_t peersSavedAt = 0;

// Gives access to the node, and publishes its new state on the way out.
class Session {
 public:
  Session() { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Session() {
    revisionCopy = node->revision();
    unreadCopy = node->unread();
    working = node->busy();
    settingsWaiting = node->settingsDirty;
    airtimeStep = (node->airtimeUsed() + kAirtimeStepMs - 1) / kAirtimeStepMs;
    peersWaiting = node->peersDirty;  // not worth a wake-up: written the next time the board is awake
    if ((node->contactsDirty || node->historyDirty || node->draftsDirty) && !saveAt)
      saveAt = (millis() + kSaveDelayMs) | 1;
    xSemaphoreGive(mutex);
  }
  Session(const Session &) = delete;
  Session &operator=(const Session &) = delete;
  Node *operator->() const { return node; }
};

static void run(void *) {
  std::optional<power::Hold> awake;
  int power = 0;
  for (;;) {
    if (radio::stressing()) {
      radio::stressOnce();
      vTaskDelay(1);
      continue;
    }
    uint32_t wait;
    {
      Session session;
      // Changing the power stops the reception: not in the middle of a packet.
      if (power != session->power() && !session->sending() && !radio::driver().isReceiving()) {
        power = session->power();
        if (!radio::setPower(power)) log_e("SX1262: power %d dBm refused", power);
      }
      session->loop();
      wait = session->waitMs();
    }
    if (!working)
      awake.reset();
    else if (!awake)
      awake.emplace();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(min(wait, kPollMs)));
  }
}

// --- Files: always from the loop() task -----------------------------------------

static std::string readBlob(const char *key) {
  std::string data(prefs.getBytesLength(key), 0);
  prefs.getBytes(key, &data[0], data.size());
  return data;
}

static std::string readFile(const char *path) {
  if (!filesReady || !LittleFS.exists(path)) return "";
  File file = LittleFS.open(path);
  std::string data(min<size_t>(file.size(), 256 * 1024), 0);
  data.resize(file.read(reinterpret_cast<uint8_t *>(&data[0]), data.size()));
  file.close();
  return data;
}

static bool writeFile(const char *path, const std::string &data) {
  static constexpr char kTemporary[] = "/new";
  File file = LittleFS.open(kTemporary, FILE_WRITE);
  if (!file) return false;
  const bool ok = file.write(reinterpret_cast<const uint8_t *>(data.data()), data.size()) == data.size();
  file.close();
  return ok && LittleFS.rename(kTemporary, path);
}

static void saveSettings() {
  std::string data;
  {
    Session session;
    data = session->saveSettings();
    session->settingsDirty = false;
  }
  if (prefs.putBytes("settings", data.data(), data.size()) != data.size()) log_e("MeshCore settings not saved");
}

static void saveAirtime() {
  const uint8_t step = airtimeStep;
  if (step != savedStep) {
    savedStep = step;
    prefs.putUChar("airtime", step);
  }
}

static bool peersDue() { return peersWaiting && millis() - peersSavedAt >= kPeersPeriodMs; }

static void saveFiles(bool withPeers) {
  struct Item {
    const char *path;
    bool Node::*dirty;
    std::string data;
  } items[] = {{kContactsPath, &Node::contactsDirty, {}},
               {kHistoryPath, &Node::historyDirty, {}},
               {kDraftsPath, &Node::draftsDirty, {}},
               {kPeersPath, &Node::peersDirty, {}}};
  {
    Session session;
    if (node->contactsDirty) items[0].data = session->saveContacts();
    if (node->historyDirty) items[1].data = session->saveHistory();
    if (node->draftsDirty) items[2].data = session->saveDrafts();
    if (node->peersDirty && withPeers) items[3].data = session->savePeers();
    for (const Item &item : items)
      if (!item.data.empty()) node->*item.dirty = false;
  }
  if (withPeers) peersSavedAt = millis();
  saveAt = 0;
  for (const Item &item : items) {
    if (item.data.empty() || writeFile(item.path, item.data)) continue;
    log_e("cannot write %s", item.path);
    Session session;
    node->*item.dirty = true;
  }
}

// --- Interface ------------------------------------------------------------------

void begin() {
  static Millis clock;
  static HardwareRng rng;
  mutex = xSemaphoreCreateMutex();
  void *memory = ps_malloc(sizeof(Node));
  if (!mutex || !memory) {
    log_e("not enough memory for MeshCore");
    return;
  }
  node = new (memory) Node(radio::driver(), clock, rng, [] { return static_cast<uint32_t>(time(nullptr)); });

  prefs.begin("mesh");
  if (!node->loadIdentity(readBlob("identity"))) {
    KeyEntropy entropy;
    node->createIdentity(entropy);
    const std::string data = node->saveIdentity();
    if (prefs.putBytes("identity", data.data(), data.size()) != data.size()) log_e("MeshCore identity not saved");
    log_i("new MeshCore identity");
  }
  node->loadSettings(readBlob("settings"));
  savedStep = prefs.getUChar("airtime", 0);
  node->restoreAirtime(savedStep * kAirtimeStepMs);
  filesReady = LittleFS.begin(true);  // the "spiffs" partition, formatted the first time
  if (!filesReady) log_e("internal storage unreadable, messages will not be kept");
  node->loadContacts(readFile(kContactsPath));
  node->loadHistory(readFile(kHistoryPath));
  node->loadPeers(readFile(kPeersPath));
  node->loadDrafts(readFile(kDraftsPath));
  node->begin();
  {
    Session publish;
  }

  if (!hal::status().radio) return;
  // Core 0: a screen refresh, on core 1, must not delay the radio. Checking a signature needs a large stack.
  if (xTaskCreatePinnedToCore(run, "mesh", 10 * 1024, nullptr, 5, &task, 0) != pdPASS) {
    task = nullptr;
    log_e("cannot create the MeshCore task");
    return;
  }
  radio::attach(task);
}

void update() {
  if (!node) return;
  if (settingsWaiting) saveSettings();
  saveAirtime();
  const uint32_t due = saveAt;
  const bool peers = peersDue();
  if (((due && static_cast<int32_t>(millis() - due) >= 0) || peers) && lv_disp_get_inactive_time(nullptr) > kQuietMs)
    saveFiles(peers);
}

void flush() {
  if (!node) return;
  if (settingsWaiting) saveSettings();
  saveAirtime();
  if (saveAt || peersWaiting) saveFiles(true);
}

uint32_t revision() { return revisionCopy; }
int unread() { return unreadCopy; }

static void wake() {
  if (task) xTaskNotifyGive(task);
}

Status status() {
  if (!node) return {};
  Status s = Session()->status();
  s.radio = task != nullptr;
  return s;
}

std::vector<Conversation> conversations() {
  if (!node) return {};
  return Session()->conversations();
}

std::vector<Message> messages(Id conversation) {
  if (!node) return {};
  return Session()->messages(conversation);
}

void markRead(Id conversation, uint32_t last) {
  if (node) Session()->markRead(conversation, last);
}

std::string lastSender() { return node ? Session()->lastSender() : ""; }
std::string draft(Id conversation) { return node ? Session()->draft(conversation) : ""; }

void setDraft(Id conversation, const std::string &text) {
  if (node) Session()->setDraft(conversation, text);
}

std::vector<Peer> peers() {
  if (!node) return {};
  return Session()->peers();
}

Reception reception() { return task ? Session()->reception() : Reception(); }
Test test() { return node ? Session()->test() : Test(); }
uint32_t testCost(Id peer) { return node ? Session()->testCost(peer) : 0; }

Result testLink(Id peer) {
  if (!task) return Result::NoRadio;
  const Result result = Session()->testLink(peer);
  wake();
  return result;
}

Result search() {
  if (!task) return Result::NoRadio;
  const Result result = Session()->search();
  wake();
  return result;
}

Result addContact(Id peer) { return node ? Session()->addContact(peer) : Result::NoRadio; }

size_t maxText(Id conversation) { return node ? Session()->maxText(conversation) : 0; }

Result send(Id conversation, const char *text) {
  if (!task) return Result::NoRadio;
  const Result result = Session()->send(conversation, text);
  wake();
  return result;
}

Result retry(uint32_t message) {
  if (!task) return Result::NoRadio;
  const Result result = Session()->retry(message);
  wake();
  return result;
}

Result announce() {
  if (!task) return Result::NoRadio;
  const Result result = Session()->announce();
  wake();
  return result;
}

Result joinChannel(const char *name) { return node ? Session()->joinChannel(name) : Result::NoRadio; }

void forget(Id conversation) {
  if (node) Session()->forget(conversation);
}

bool setName(const char *name) { return node && Session()->setName(name); }

void setTransmit(bool allowed) {
  if (node) Session()->setTransmit(allowed);
  wake();
}

void setPower(int dbm) {
  if (node) Session()->setPower(dbm);
  wake();
}

void setRegion(Region region) {
  if (node) Session()->setRegion(region);
}

}  // namespace messaging

uint32_t meshIdleMs() {
  using namespace messaging;
  if (!task) return UINT32_MAX;
  if (radio::interruptPending()) {
    xTaskNotifyGive(task);
    return 0;
  }
  if (working || radio::stressing()) return 0;
  if (radio::deaf()) return kPollMs;
  const uint32_t due = saveAt;
  if (!due) return UINT32_MAX;
  const int32_t left = static_cast<int32_t>(due - millis());
  return left > 0 ? left : 0;
}
