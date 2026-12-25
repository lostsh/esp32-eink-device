// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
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
// Protected by `mutex`.
static bool radioDisabled = false, gpsOn = false, railOn = true;
static uint32_t usedAt = 0;
static uint32_t routes[2];  // link between each pin and the SPI controller

// Port 0 of the expander controls nothing but this regulator.
static void setRail(bool on) {
  for (int i = 0; i < 3; i++) {
    if (pca9555_set_value(I2C_NUM_0, on ? 0xFF : 0x00, 0) == ESP_OK) {
      railOn = on;
      return;
    }
    delay(2);
  }
  log_e("radio and GPS power: command refused");
}

static void restoreBus() {
  digitalWrite(PIN_LORA_CS, HIGH);
  for (int i = 0; i < 2; i++) GPIO.func_out_sel_cfg[kBusPins[i]].val = routes[i];
}

// Radio powered for the GPS only. Held in reset its current is not specified, and after a reset it stays
// in standby (0.6 mA): put it to sleep (under 1 µA). CS stays high, a falling edge would wake it.
static void sleepRadio() {
  digitalWrite(PIN_LORA_RST, LOW);
  delay(1);
  digitalWrite(PIN_LORA_RST, HIGH);
  delay(1);  // BUSY takes a moment to rise
  const uint32_t start = millis();
  while (digitalRead(PIN_LORA_BUSY) && millis() - start < 50) delay(1);
  if (digitalRead(PIN_LORA_BUSY)) log_e("SX1262: busy after reset");
  SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_LORA_CS, LOW);
  SPI.transfer(0x84);  // SetSleep, nothing kept
  SPI.transfer(0x00);
  digitalWrite(PIN_LORA_CS, HIGH);
  SPI.endTransaction();
}

void begin() {
  mutex = xSemaphoreCreateRecursiveMutex();
  // Both CS lines must be high before the first exchange, otherwise both chips answer.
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
  log_i("radio off; its power supply is cut unless the GPS or the SD card is in use");
}

void powerGps(bool on) {
  Lock lock;  // turns the supply on
  gpsOn = on;
  if (!radioDisabled) return;
  if (on)
    sleepRadio();
  else
    cutRail();
}

void cutRail() {
  if (!railOn) return;
  // Before the supply: a serial line left high would power the GPS.
  for (int pin : {PIN_GPS_TX, PIN_GPS_RX}) pinMode(pin, INPUT_PULLDOWN);
  digitalWrite(PIN_LORA_RST, LOW);
  digitalWrite(PIN_LORA_CS, LOW);
  for (int i = 0; i < 2; i++) {
    const auto pin = static_cast<gpio_num_t>(kBusPins[i]);
    routes[i] = GPIO.func_out_sel_cfg[pin].val;
    gpio_set_level(pin, 0);
    gpio_matrix_out(pin, SIG_GPIO_OUT_IDX, false, false);  // the pin leaves the SPI controller
  }
  setRail(false);
  if (!railOn) return;
  restoreBus();
  usedAt = millis();  // next attempt in one second
}

void idle() {
  const TryLock lock;
  if (lock && radioDisabled && !gpsOn && railOn && millis() - usedAt >= kRailIdleMs) cutRail();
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
