#include "spi_bus.h"

#include <Arduino.h>

#include "pins.h"

namespace spi_bus {

static SemaphoreHandle_t mutex;

void begin() {
  mutex = xSemaphoreCreateRecursiveMutex();
  // Les deux CS doivent être hauts avant le premier échange, sinon les deux puces répondent.
  for (int cs : {PIN_LORA_CS, PIN_SD_CS}) {
    pinMode(cs, OUTPUT);
    digitalWrite(cs, HIGH);
  }
  SPI.begin(PIN_SPI_SCLK, PIN_SPI_MISO, PIN_SPI_MOSI);
}

Lock::Lock() { xSemaphoreTakeRecursive(mutex, portMAX_DELAY); }
Lock::~Lock() { xSemaphoreGiveRecursive(mutex); }

TryLock::TryLock() : held_(xSemaphoreTakeRecursive(mutex, 0) == pdTRUE) {}
TryLock::~TryLock() {
  if (held_) xSemaphoreGiveRecursive(mutex);
}

}  // namespace spi_bus
