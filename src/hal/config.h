#pragma once
#include <string>

#include "pins.h"

namespace hal {

// Contents of /config.json on the SD card.
struct Config {
  std::string ssid, password, city = "Paris";
  std::string contact;  // address or site given to the queried services, optional
  int vcomMv = EPD_VCOM_MV;
};

// Returns nullptr, or the reason why Wi-Fi is not configured.
const char *readConfig(Config &out);

}  // namespace hal
