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

static constexpr uint32_t kSaveDelayMs = 60 * 1000;  // limite l'usure de la flash
static constexpr uint32_t kQuietMs = 2000;           // pas d'écriture pendant une saisie
static constexpr uint32_t kPollMs = 500;             // rattrape une interruption perdue
static constexpr uint32_t kAirtimeStepMs = 30 * 1000;
static constexpr char kContactsPath[] = "/contacts", kHistoryPath[] = "/history";

class Millis : public mesh::MillisecondClock {
 public:
  unsigned long getMillis() override { return millis(); }
};

class HardwareRng : public mesh::RNG {
 public:
  void random(uint8_t *out, size_t size) override { esp_fill_random(out, size); }
};

// Pour la clé privée. Wi-Fi éteint, le générateur de la puce n'est qu'un algorithme : on lui
// branche le bruit de l'ADC, puis on y mêle celui du récepteur LoRa.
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
static Node *node;  // en PSRAM ; protégé par `mutex`
static TaskHandle_t task;
static Preferences prefs;  // tâche loop() seulement, comme LittleFS
static bool filesReady = false;

// Copies lisibles sans attendre : loop() les consulte à chaque tour.
static std::atomic<uint32_t> revisionCopy{0};
static std::atomic<int> unreadCopy{0};
static std::atomic<bool> working{false}, settingsWaiting{false};
static std::atomic<uint32_t> saveAt{0};  // 0 : rien à écrire
static std::atomic<uint8_t> airtimeStep{0};
static uint8_t savedStep = 0;

// Donne accès au nœud, et publie son nouvel état en sortant.
class Session {
 public:
  Session() { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Session() {
    revisionCopy = node->revision();
    unreadCopy = node->unread();
    working = node->busy();
    settingsWaiting = node->settingsDirty;
    airtimeStep = (node->airtimeUsed() + kAirtimeStepMs - 1) / kAirtimeStepMs;
    if ((node->contactsDirty || node->historyDirty) && !saveAt) saveAt = (millis() + kSaveDelayMs) | 1;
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
      if (power != session->power() && !session->sending()) {
        power = session->power();
        if (!radio::setPower(power)) log_e("SX1262 : puissance %d dBm refusée", power);
      }
      session->loop();
      wait = session->waitMs();
    }
    if (!working) awake.reset();
    else if (!awake) awake.emplace();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(min(wait, kPollMs)));
  }
}

// --- Fichiers : toujours depuis la tâche loop() ---------------------------------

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
  if (prefs.putBytes("settings", data.data(), data.size()) != data.size()) log_e("réglages MeshCore non enregistrés");
}

static void saveFiles() {
  std::string contacts, history;
  {
    Session session;
    if (session->contactsDirty) contacts = session->saveContacts();
    if (session->historyDirty) history = session->saveHistory();
    session->contactsDirty = session->historyDirty = false;
  }
  saveAt = 0;
  const bool contactsOk = contacts.empty() || writeFile(kContactsPath, contacts);
  const bool historyOk = history.empty() || writeFile(kHistoryPath, history);
  if (contactsOk && historyOk) return;
  log_e("écriture des messages impossible");
  Session session;
  session->contactsDirty |= !contactsOk;
  session->historyDirty |= !historyOk;
}

// --- Interface ------------------------------------------------------------------

void begin() {
  static Millis clock;
  static HardwareRng rng;
  mutex = xSemaphoreCreateMutex();
  void *memory = ps_malloc(sizeof(Node));
  if (!mutex || !memory) {
    log_e("mémoire insuffisante pour MeshCore");
    return;
  }
  node = new (memory) Node(radio::driver(), clock, rng, [] { return static_cast<uint32_t>(time(nullptr)); });

  prefs.begin("mesh");
  if (!node->loadIdentity(readBlob("identity"))) {
    KeyEntropy entropy;
    node->createIdentity(entropy);
    const std::string data = node->saveIdentity();
    if (prefs.putBytes("identity", data.data(), data.size()) != data.size()) log_e("identité MeshCore non enregistrée");
    log_i("nouvelle identité MeshCore");
  }
  node->loadSettings(readBlob("settings"));
  savedStep = prefs.getUChar("airtime", 0);
  node->restoreAirtime(savedStep * kAirtimeStepMs);
  filesReady = LittleFS.begin(true);  // la partition « spiffs », formatée la première fois
  if (!filesReady) log_e("mémoire interne illisible, messages non conservés");
  node->loadContacts(readFile(kContactsPath));
  node->loadHistory(readFile(kHistoryPath));
  node->begin();
  { Session publish; }

  if (!hal::status().radio) return;
  // Même cœur et même priorité que l'ancienne tâche radio. La vérification d'une signature
  // demande une grande pile.
  if (xTaskCreatePinnedToCore(run, "mesh", 10 * 1024, nullptr, 5, &task, 0) != pdPASS) {
    task = nullptr;
    log_e("tâche MeshCore impossible à créer");
    return;
  }
  radio::attach(task);
}

void update() {
  if (!node) return;
  if (settingsWaiting) saveSettings();
  const uint8_t step = airtimeStep;
  if (step != savedStep) {
    savedStep = step;
    prefs.putUChar("airtime", step);
  }
  const uint32_t due = saveAt;
  if (due && static_cast<int32_t>(millis() - due) >= 0 && lv_disp_get_inactive_time(nullptr) > kQuietMs) saveFiles();
}

void flush() {
  if (!node) return;
  if (settingsWaiting) saveSettings();
  if (saveAt) saveFiles();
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

void markRead(Id conversation) {
  if (node) Session()->markRead(conversation);
}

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
