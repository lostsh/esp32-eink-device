#include "config.h"

#include <ArduinoJson.h>
#include <SD.h>

#include "hal.h"
#include "spi_bus.h"

namespace hal {

bool readFile(const char *path, std::string &out) {
  static constexpr size_t kMaxSize = 64 * 1024;
  if (!status().sd) return false;
  spi_bus::Lock lock;
  File f = SD.open(path);
  if (!f || f.isDirectory() || f.size() > kMaxSize) return false;
  out.resize(f.size());
  const bool ok = f.read(reinterpret_cast<uint8_t *>(&out[0]), out.size()) == out.size();
  f.close();
  return ok;
}

const char *readConfig(Config &out) {
  if (!status().sd) return "Carte SD absente";
  std::string text;
  if (!readFile("/config.json", text)) return "config.json absent de la carte SD";
  JsonDocument doc;
  if (deserializeJson(doc, text) != DeserializationError::Ok) return "config.json est mal formé";
  out.ssid = doc["wifi_ssid"] | "";
  out.password = doc["wifi_password"] | "";
  out.city = doc["city"] | "Paris";
  out.contact = doc["contact"] | "";
  const int vcom = doc["vcom_mv"] | EPD_VCOM_MV;
  if (vcom >= 500 && vcom <= 3000) out.vcomMv = vcom;
  return out.ssid.empty() ? "wifi_ssid manque dans config.json" : nullptr;
}

}  // namespace hal
