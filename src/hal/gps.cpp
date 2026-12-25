#include "gps.h"

#include <Arduino.h>

#include "pins.h"
#include "power.h"

namespace gps {

static constexpr uint32_t kListenMs = 2500;  // les modules émettent une rafale par seconde

// Vrai si une trame NMEA (« $GN », « $GP »…) arrive.
static bool talking() {
  const uint32_t start = millis();
  char previous = 0;
  while (millis() - start < kListenMs) {
    while (Serial1.available()) {
      const char c = Serial1.read();
      if (previous == '$' && c == 'G') return true;
      previous = c;
    }
    delay(10);
  }
  return false;
}

static void sleepUblox() {
  // UBX-RXM-PMREQ : veille logicielle sans limite de durée, réveil par une activité sur RXD.
  uint8_t m[] = {0xB5, 0x62, 0x02, 0x41, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x06, 0, 0, 0, 0x08, 0, 0, 0, 0, 0};
  for (size_t i = 2; i < sizeof m - 2; i++) {
    m[sizeof m - 2] += m[i];
    m[sizeof m - 1] += m[sizeof m - 2];
  }
  Serial1.write(m, sizeof m);
}

static void run(void *) {
  {
    const power::Hold awake;
    const struct {
      uint32_t baud;
      const char *name;
      void (*sleep)();
    } kModules[] = {{38400, "MIA-M10Q", sleepUblox}, {9600, "L76K", nullptr}};
    bool found = false;
    for (const auto &m : kModules) {
      Serial1.begin(m.baud, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
      found = talking();
      // Ni commande de veille ni broche reliée sur cette carte (PCAS12 est ignorée, vérifié).
      if (found && !m.sleep) log_i("GPS %s : ne sait pas dormir, à couper avec la radio (Réglages)", m.name);
      if (found && m.sleep) {
        m.sleep();
        Serial1.flush();
        delay(1500);
        while (Serial1.available()) Serial1.read();
        const bool asleep = !talking();
        log_i("GPS %s : %s", m.name, asleep ? "endormi, plus aucune trame" : "émet toujours, veille refusée");
      }
      Serial1.end();
      if (found) break;
    }
    if (!found) log_i("GPS muet : absent ou déjà endormi");
    // Lignes détachées de l'UART0 : un message système sur TX réveillerait le module.
    pinMode(PIN_GPS_TX, INPUT_PULLUP);
    pinMode(PIN_GPS_RX, INPUT_PULLUP);
  }
  vTaskDelete(nullptr);
}

void sleepAsync() {
  xTaskCreatePinnedToCore(run, "gps", 4096, nullptr, 1, nullptr, 0);
}

}  // namespace gps
