#include "spi_bus.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>

extern "C" {
#include <board/pca9555.h>
}

#include "pins.h"

namespace spi_bus {

static constexpr uint32_t kRailIdleMs = 1000;
static constexpr int kBusPins[] = {PIN_SPI_SCLK, PIN_SPI_MOSI};

static SemaphoreHandle_t mutex;
// Protégés par `mutex`.
static bool radioDisabled = false, railOn = true;
static uint32_t usedAt = 0;
static uint32_t routes[2];  // liaison de chaque broche avec le contrôleur SPI

// Le port 0 de l'expandeur ne commande que ce régulateur.
static void setRail(bool on) {
  for (int i = 0; i < 3; i++) {
    if (pca9555_set_value(I2C_NUM_0, on ? 0xFF : 0x00, 0) == ESP_OK) {
      railOn = on;
      return;
    }
    delay(2);
  }
  log_e("alimentation radio et GPS : commande refusée");
}

static void restoreBus() {
  digitalWrite(PIN_LORA_CS, HIGH);
  for (int i = 0; i < 2; i++) GPIO.func_out_sel_cfg[kBusPins[i]].val = routes[i];
}

void begin() {
  mutex = xSemaphoreCreateRecursiveMutex();
  // Les deux CS doivent être hauts avant le premier échange, sinon les deux puces répondent.
  for (int cs : {PIN_LORA_CS, PIN_SD_CS}) {
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);
  }
  SPI.begin(PIN_SPI_SCLK, PIN_SPI_MISO, PIN_SPI_MOSI);
}

void disableRadio() {
  Lock lock;
  radioDisabled = true;
  pinMode(PIN_LORA_RST, OUTPUT);
  digitalWrite(PIN_LORA_RST, LOW);
  for (int pin : {PIN_LORA_IRQ, PIN_LORA_BUSY, PIN_GPS_TX, PIN_GPS_RX}) pinMode(pin, INPUT_PULLDOWN);
  log_i("radio et GPS coupés, sauf pendant les accès SD");
}

void cutRail() {
  if (!railOn) return;
  digitalWrite(PIN_LORA_RST, LOW);
  digitalWrite(PIN_LORA_CS, LOW);
  for (int i = 0; i < 2; i++) {
    const auto pin = static_cast<gpio_num_t>(kBusPins[i]);
    routes[i] = GPIO.func_out_sel_cfg[pin].val;
    gpio_set_level(pin, 0);
    gpio_matrix_out(pin, SIG_GPIO_OUT_IDX, false, false);  // la broche quitte le contrôleur SPI
  }
  setRail(false);
  if (!railOn) return;
  restoreBus();
  usedAt = millis();  // prochain essai dans une seconde
}

void idle() {
  const TryLock lock;
  if (lock && radioDisabled && railOn && millis() - usedAt >= kRailIdleMs) cutRail();
}

Lock::Lock() {
  xSemaphoreTakeRecursive(mutex, portMAX_DELAY);
  if (railOn) return;
  setRail(true);
  delay(2);
  restoreBus();
}

Lock::~Lock() {
  usedAt = millis();
  xSemaphoreGiveRecursive(mutex);
}

TryLock::TryLock() : held_(xSemaphoreTakeRecursive(mutex, 0) == pdTRUE) {}
TryLock::~TryLock() {
  if (held_) xSemaphoreGiveRecursive(mutex);
}

}  // namespace spi_bus
