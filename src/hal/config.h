#pragma once
#include <string>

#include "pins.h"

namespace hal {

// Contenu de /config.json sur la carte SD.
struct Config {
  std::string ssid, password, city = "Paris";
  std::string contact;  // adresse ou site indiqué aux services interrogés, facultatif
  int vcomMv = EPD_VCOM_MV;
};

// Renvoie nullptr, ou la raison pour laquelle le Wi-Fi n'est pas configuré.
const char *readConfig(Config &out);

// Lit un fichier entier de la SD (64 Ko au plus).
bool readFile(const char *path, std::string &out);

}  // namespace hal
