// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "feeds/service.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_sntp.h>

#include <functional>

#include "feeds/articles.h"
#include "feeds/parse.h"
#include "hal/config.h"
#include "hal/hal.h"
#include "hal/power.h"
#include "hal/rtc.h"
#include "hal/storage.h"

// CISA "Known Exploited Vulnerabilities" catalog, as served by CIRCL.
#define CISA_CATALOG "405284c2-e461-4670-8979-7fd2c9755a60"

extern const uint8_t caBundle[] asm("_binary_data_ca_bundle_bin_start");

namespace feeds {

static constexpr char kCachePath[] = "/cache/dashboard.json";
static constexpr uint32_t kSyncPeriodMs = 3 * 3600 * 1000;
static constexpr uint32_t kRetryPeriodMs = 15 * 60 * 1000;
static constexpr uint32_t kReadTimeoutMs = 10000;  // tolerated silence
static constexpr uint32_t kFetchBudgetMs = 40000;  // one request, start to finish
static constexpr uint32_t kSyncBudgetMs = 150000;  // past this, no new request
static constexpr uint32_t kTextBudgetMs = 60000;   // past this, the texts of the alerts wait for the next sync
static constexpr uint32_t kMaxBody = 256 * 1024;   // of a response: the rest is not read

static SemaphoreHandle_t mutex;
static Snapshot shared;
static uint32_t rev = 0;
static String userAgent;        // used by the sync task only
static uint32_t syncStart = 0;  // same
static uint32_t lastAttempt = 0;
static bool attempted = false;

struct Guard {
  Guard() { xSemaphoreTake(mutex, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(mutex); }
};

// Once the deadline has passed, behaves like a connection closed by the server.
class TlsClient : public WiFiClientSecure {
 public:
  ~TlsClient() { TlsClient::stop(); }

  // The library leaves socket = 0 after stop(): the next stop() would close
  // descriptor 0, which may be a file on the SD card.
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

// --- Byte sources -----------------------------------------------------------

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
    if (total_ >= kMaxBody) return false;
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
        total_ += n;
        return true;
      }
      if (!stream_->connected() || millis() - start > kReadTimeoutMs) return false;
      delay(5);
    }
    return false;
  }

  WiFiClient *stream_;
  int left_;  // -1: unknown size, read until the connection closes
  uint8_t buffer_[1024];
  size_t pos_ = 0, size_ = 0;
  uint32_t total_ = 0;
};

class StringBody : public ByteSource {
 public:
  explicit StringBody(const std::string &s) : s_(s) {}
  int read() override { return pos_ < s_.size() ? static_cast<uint8_t>(s_[pos_++]) : -1; }

 private:
  const std::string &s_;
  size_t pos_ = 0;
};

// --- Network ----------------------------------------------------------------

static bool fetch(const std::string &url, const std::function<bool(ByteSource &)> &parse, int attempts = 2) {
  for (int attempt = 0; attempt < attempts; attempt++) {
    if (attempt) delay(1500);
    if (WiFi.status() != WL_CONNECTED || millis() - syncStart > kSyncBudgetMs) return false;
    TlsClient client;
    client.setCACertBundle(caBundle);
    client.setHandshakeTimeout(15);
    HTTPClient http;
    http.useHTTP10(true);  // no chunked encoding: the body can be read as is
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
    client.stop();  // before end(), which would read the rest of the response
    http.end();
    log_i("%s: HTTP %d, %s, %u bytes free", url.c_str(), code, ok ? "read" : "failed", ESP.getFreeHeap());
    if (ok) return true;
  }
  return false;
}

static std::string urlEncode(const std::string &s) {
  std::string out;
  char hex[4];
  for (const unsigned char c : s) {
    if (isalnum(c))
      out += c;
    else
      out += (snprintf(hex, sizeof hex, "%%%02X", c), hex);
  }
  return out;
}

static bool fetchWeather(const std::string &city, Weather &w) {
  // `w` keeps the previous weather until the new one is complete.
  Weather fresh;
  if (w.query == city) {
    fresh.city = w.city;
    fresh.latitude = w.latitude;
    fresh.longitude = w.longitude;
  } else {
    if (!fetch("https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&name=" + urlEncode(city),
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
  return "Cannot connect to Wi-Fi";
}

// The system time may already come from the RTC: wait for the NTP answer itself.
static void syncClock() {
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTzTime(rtc::kTimezone, "fr.pool.ntp.org", "pool.ntp.org");
  bool done = false;
  for (int i = 0; i < 80 && !done; i++) {
    delay(100);
    done = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
  }
  sntp_stop();
  if (done)
    rtc::save();
  else
    log_e("no NTP answer");
}

static std::string nowText() {
  tm t;
  if (!rtc::now(&t)) return "";
  char text[24];
  strftime(text, sizeof text, "%d %b, %H:%M", &t);
  return text;
}

static std::string runSync(Dashboard &d) {
  syncStart = millis();
  hal::Config config;
  if (const char *error = hal::readConfig(config)) return error;
  if (const char *error = connect(config)) return error;
  userAgent = "eink-dashboard/1.0";
  if (!config.contact.empty()) userAgent += String(" (+") + config.contact.c_str() + ")";

  syncClock();
  const std::string now = nowText();
  int failed = 0;
  const auto section = [&](const char *url, const std::function<bool(ByteSource &, Section &)> &parse, Section &s) {
    if (fetch(url, [&](ByteSource &in) { return parse(in, s); })) return true;
    s.stale = true;
    failed++;
    return false;
  };
  // The text of an article goes to the card as soon as it is read: one at a time in memory.
  const auto withTexts = [](bool (*parse)(ByteSource &, Section &, const OnText &)) {
    return [parse](ByteSource &in, Section &s) {
      const Section before = s;
      return parse(in, s, [&](Item &item, const std::string &html) {
        keepText(item, before, html);
        // The SD driver waits for a busy card without a pause (up to 0.25 s a write): several texts in a row could
        // keep the idle task of this core from running for 5 s, and its watchdog restarts the board.
        delay(2);
      });
    };
  };
  if (!fetchWeather(config.city, d.weather)) {
    d.weather.stale = true;
    failed++;
  }
  const Section alertsBefore = d.alerts;
  const bool alerts = section("https://cert.cyber.gouv.fr/alerte/feed/", parseCertFr, d.alerts);
  section("https://vulnerability.circl.lu/api/kev/?per_page=12&page=1&vulnerability_lookup_origin=" CISA_CATALOG,
          withTexts(parseExploited), d.exploited);
  section("https://lobste.rs/rss", parseLobsters, d.lobsters);
  section("https://linuxfr.org/news.atom", withTexts(parseLinuxFr), d.linuxfr);
  // Last: one connection per text, but only for the new alerts.
  if (alerts)
    keepAlerts(d.alerts, alertsBefore, [](const Item &alert, std::string &html) {
      if (millis() - syncStart > kTextBudgetMs) return false;
      return fetch(alertUrl(alert), [&](ByteSource &in) { return parseAlert(in, alert, html); }, 1);
    });

  if (failed == 5) return "No source could be reached";
  d.syncedAt = now;
  // Without a card, or if it is full, the texts of the previous list stay.
  if (storage::write(kCachePath, serialize(d))) removeOldTexts(d);
  return "";
}

static void syncTask(void *) {
  {
    // Separate block: vTaskDelete() would not destroy these objects.
    const power::Hold awake;
    Dashboard data = snapshot().data;
    const std::string error = runSync(data);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    log_i("sync: %s, lowest free heap since boot %u bytes", error.empty() ? "OK" : error.c_str(), ESP.getMinFreeHeap());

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
  std::string json;
  if (power::unstable() || !storage::read(kCachePath, json)) return;
  StringBody body(json);
  deserialize(body, shared.data);
}

void sync() {
  Guard guard;
  if (shared.state == SyncState::Running) return;
  attempted = true;
  lastAttempt = millis();
  // Core 0, with the Wi-Fi stack. The TLS handshake needs a large stack.
  const bool started = xTaskCreatePinnedToCore(syncTask, "sync", 16 * 1024, nullptr, 1, nullptr, 0) == pdPASS;
  shared.state = started ? SyncState::Running : SyncState::Failed;
  shared.message = started ? "" : "Out of memory";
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
