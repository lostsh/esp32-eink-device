#include "feeds/service.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <SD.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <functional>

#include "feeds/parse.h"
#include "hal/config.h"
#include "hal/hal.h"
#include "hal/spi_bus.h"

// Catalogue « Known Exploited Vulnerabilities » de la CISA, tel que servi par CIRCL.
#define CISA_CATALOG "405284c2-e461-4670-8979-7fd2c9755a60"

extern const uint8_t caBundle[] asm("_binary_data_ca_bundle_bin_start");

namespace feeds {

static constexpr char kCacheDir[] = "/cache";
static constexpr char kCachePath[] = "/cache/dashboard.json";
static constexpr char kCacheTmp[] = "/cache/dashboard.tmp";
static constexpr char kTimezone[] = "CET-1CEST,M3.5.0,M10.5.0/3";
static constexpr uint32_t kSyncPeriodMs = 3 * 3600 * 1000;
static constexpr uint32_t kRetryPeriodMs = 15 * 60 * 1000;
static constexpr uint32_t kReadTimeoutMs = 10000;   // silence toléré
static constexpr uint32_t kFetchBudgetMs = 40000;   // une requête, du début à la fin
static constexpr uint32_t kSyncBudgetMs = 150000;   // au-delà, plus de nouvelle requête

static SemaphoreHandle_t mutex;
static Snapshot shared;
static uint32_t rev = 0;
static String userAgent;  // utilisé par la seule tâche de synchro
static uint32_t syncStart = 0;  // idem
static uint32_t lastAttempt = 0;
static bool attempted = false;

struct Guard {
  Guard() { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(mutex); }
};

// Une fois l'échéance passée, se comporte comme une connexion fermée par le serveur.
class TlsClient : public WiFiClientSecure {
 public:
  ~TlsClient() { TlsClient::stop(); }

  // La bibliothèque laisse socket = 0 après stop() : le stop() suivant fermerait le
  // descripteur 0, qui peut être un fichier de la carte SD.
  void stop() override {
    WiFiClientSecure::stop();
    sslclient->socket = -1;
  }

  using WiFiClientSecure::read;
  int available() override { return expired() ? 0 : WiFiClientSecure::available(); }
  int read() override { return expired() ? -1 : WiFiClientSecure::read(); }
  int read(uint8_t *buf, size_t size) override { return expired() ? -1 : WiFiClientSecure::read(buf, size); }
  uint8_t connected() override { return expired() ? 0 : WiFiClientSecure::connected(); }

 private:
  bool expired() const { return millis() - start_ > kFetchBudgetMs; }
  const uint32_t start_ = millis();
};

// --- Sources d'octets -------------------------------------------------------

class HttpBody : public ByteSource {
 public:
  explicit HttpBody(HTTPClient &http) : stream_(http.getStreamPtr()), left_(http.getSize()) {}

  int read() override {
    if (pos_ == size_ && !fill()) return -1;
    return buffer_[pos_++];
  }

 private:
  bool fill() {
    pos_ = size_ = 0;
    const uint32_t start = millis();
    while (left_ != 0 && stream_) {
      const int available = stream_->available();
      if (available > 0) {
        size_t want = min<size_t>(available, sizeof buffer_);
        if (left_ > 0) want = min<size_t>(want, left_);
        const int n = stream_->read(buffer_, want);
        if (n <= 0) return false;
        if (left_ > 0) left_ -= n;
        size_ = n;
        return true;
      }
      if (!stream_->connected() || millis() - start > kReadTimeoutMs) return false;
      delay(5);
    }
    return false;
  }

  WiFiClient *stream_;
  int left_;  // -1 : taille inconnue, on lit jusqu'à la fermeture
  uint8_t buffer_[1024];
  size_t pos_ = 0, size_ = 0;
};

class StringBody : public ByteSource {
 public:
  explicit StringBody(const std::string &s) : s_(s) {}
  int read() override { return pos_ < s_.size() ? static_cast<uint8_t>(s_[pos_++]) : -1; }

 private:
  const std::string &s_;
  size_t pos_ = 0;
};

// --- Carte SD ---------------------------------------------------------------

// Écrit à côté puis renomme : une coupure ne détruit pas le cache précédent.
static void writeCache(const std::string &json) {
  spi_bus::Lock lock;
  SD.mkdir(kCacheDir);
  File f = SD.open(kCacheTmp, FILE_WRITE);
  if (!f) return;
  const bool ok = f.write(reinterpret_cast<const uint8_t *>(json.data()), json.size()) == json.size();
  f.close();
  if (!ok) return;
  SD.remove(kCachePath);
  SD.rename(kCacheTmp, kCachePath);
}

// --- Réseau -----------------------------------------------------------------

static bool fetch(const std::string &url, const std::function<bool(ByteSource &)> &parse) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (attempt) delay(1500);
    if (WiFi.status() != WL_CONNECTED || millis() - syncStart > kSyncBudgetMs) return false;
    TlsClient client;
    client.setCACertBundle(caBundle);
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.useHTTP10(true);  // pas de découpage « chunked » : le corps se lit tel quel
    http.setReuse(false);
    http.setConnectTimeout(kReadTimeoutMs);
    http.setTimeout(kReadTimeoutMs);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!http.begin(client, url.c_str())) continue;
    http.setUserAgent(userAgent);
    const int code = http.GET();
    bool ok = false;
    if (code == HTTP_CODE_OK) {
      HttpBody body(http);
      ok = parse(body);
    }
    client.stop();  // avant end(), qui lirait le reste de la réponse
    http.end();
    log_i("%s : HTTP %d, %s, %u octets libres", url.c_str(), code, ok ? "lu" : "échec", ESP.getFreeHeap());
    if (ok) return true;
  }
  return false;
}

static std::string urlEncode(const std::string &s) {
  std::string out;
  char hex[4];
  for (const unsigned char c : s) {
    if (isalnum(c)) out += c;
    else out += (snprintf(hex, sizeof hex, "%%%02X", c), hex);
  }
  return out;
}

static bool fetchWeather(const std::string &city, Weather &w) {
  // `w` garde la météo précédente tant que la nouvelle n'est pas complète.
  Weather fresh;
  if (w.query == city) {
    fresh.city = w.city;
    fresh.latitude = w.latitude;
    fresh.longitude = w.longitude;
  } else {
    if (!fetch("https://geocoding-api.open-meteo.com/v1/search?count=1&language=fr&name=" + urlEncode(city),
               [&](ByteSource &in) { return parsePlace(in, fresh); }))
      return false;
  }
  fresh.query = city;
  char url[400];
  snprintf(url, sizeof url,
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&hourly=temperature_2m,precipitation_probability,precipitation"
           "&daily=temperature_2m_max,temperature_2m_min,weather_code,sunrise,sunset,wind_speed_10m_max"
           "&forecast_days=1&timezone=auto",
           fresh.latitude, fresh.longitude);
  if (!fetch(url, [&](ByteSource &in) { return parseWeather(in, fresh); })) return false;
  w = fresh;
  return true;
}

static const char *connect(const hal::Config &c) {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin(c.ssid.c_str(), c.password.c_str());
  for (int i = 0; i < 200; i++) {
    if (WiFi.status() == WL_CONNECTED) return nullptr;
    delay(100);
  }
  return "Connexion Wi-Fi impossible";
}

static std::string nowText() {
  configTzTime(kTimezone, "fr.pool.ntp.org", "pool.ntp.org");
  tm t;
  if (!getLocalTime(&t, 8000)) return "";
  char text[24];
  strftime(text, sizeof text, "%d/%m à %H:%M", &t);
  return text;
}

static std::string runSync(Dashboard &d) {
  syncStart = millis();
  hal::Config config;
  if (const char *error = hal::readConfig(config)) return error;
  if (const char *error = connect(config)) return error;
  userAgent = "eink-dashboard/1.0";
  if (!config.contact.empty()) userAgent += String(" (+") + config.contact.c_str() + ")";

  const std::string now = nowText();
  int failed = 0;
  const auto section = [&](const char *url, bool (*parse)(ByteSource &, Section &), Section &s) {
    if (fetch(url, [&](ByteSource &in) { return parse(in, s); })) return;
    s.stale = true;
    failed++;
  };
  if (!fetchWeather(config.city, d.weather)) {
    d.weather.stale = true;
    failed++;
  }
  section("https://cert.cyber.gouv.fr/alerte/feed/", parseCertFr, d.alerts);
  section("https://vulnerability.circl.lu/api/kev/?per_page=12&page=1&vulnerability_lookup_origin=" CISA_CATALOG, parseExploited, d.exploited);
  section("https://lobste.rs/rss", parseLobsters, d.lobsters);
  section("https://linuxfr.org/news.atom", parseLinuxFr, d.linuxfr);

  if (failed == 5) return "Aucune source joignable";
  d.syncedAt = now;
  writeCache(serialize(d));
  return "";
}

static void syncTask(void *) {
  {
    // Bloc à part : vTaskDelete() ne détruirait pas ces objets.
    Dashboard data = snapshot().data;
    const std::string error = runSync(data);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);

    Guard guard;
    shared.data = std::move(data);
    shared.state = error.empty() ? SyncState::Idle : SyncState::Failed;
    shared.message = error;
    rev++;
  }
  vTaskDelete(nullptr);
}

// --- Interface --------------------------------------------------------------

void begin() {
  mutex = xSemaphoreCreateMutex();
  // Le fichier temporaire est le seul qui reste après une coupure juste avant le renommage.
  for (const char *path : {kCachePath, kCacheTmp}) {
    std::string json;
    if (!hal::readFile(path, json)) continue;
    StringBody body(json);
    if (deserialize(body, shared.data)) return;
  }
}

void sync() {
  Guard guard;
  if (shared.state == SyncState::Running) return;
  attempted = true;
  lastAttempt = millis();
  // Cœur 0, avec la pile Wi-Fi. La négociation TLS demande une grande pile.
  const bool started = xTaskCreatePinnedToCore(syncTask, "sync", 16 * 1024, nullptr, 1, nullptr, 0) == pdPASS;
  shared.state = started ? SyncState::Running : SyncState::Failed;
  shared.message = started ? "" : "Mémoire insuffisante";
  rev++;
}

bool syncDue() {
  Guard guard;
  if (shared.state == SyncState::Running) return false;
  return !attempted || millis() - lastAttempt > (shared.state == SyncState::Failed ? kRetryPeriodMs : kSyncPeriodMs);
}

uint32_t revision() {
  Guard guard;
  return rev;
}

Snapshot snapshot() {
  Guard guard;
  return shared;
}

}  // namespace feeds
