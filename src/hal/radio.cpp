// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "radio.h"

#include <Arduino.h>
#include <RadioLib.h>

#include <algorithm>
#include <atomic>

#include "mesh/radio_plan.h"
#include "pins.h"
#include "spi_bus.h"

namespace radio {

static constexpr float kTcxoVolts = 2.4;
static constexpr RadioLibIrqFlags_t kRxFlags = RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED);
static constexpr uint32_t kActivityFlags = RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID |
                                           RADIOLIB_SX126X_IRQ_HEADER_VALID | RADIOLIB_SX126X_IRQ_HEADER_ERR;

static SX1262 chip = new Module(PIN_LORA_CS, PIN_LORA_IRQ, PIN_LORA_RST, PIN_LORA_BUSY, SPI);
static std::atomic<TaskHandle_t> task{nullptr};
static portMUX_TYPE statsMux = portMUX_INITIALIZER_UNLOCKED;
static hal::RadioStats current;
static std::atomic<bool> listening{false}, sending{false};
static std::atomic<bool> stress{false};
static std::atomic<uint32_t> stressOps{0}, stressErrors{0};

static void IRAM_ATTR onInterrupt() {
  const TaskHandle_t waiting = task;
  if (!waiting) return;
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(waiting, &woken);
  portYIELD_FROM_ISR(woken);
}

// Under spi_bus::Lock. The preamble is reported in the flags, but does not wake the board.
static void listen() {
  const int state = chip.startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF, kRxFlags, RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
  listening = state == RADIOLIB_ERR_NONE;
}

class Driver : public mesh::Radio {
 public:
  int recvRaw(uint8_t *bytes, int size) override {
    // The line stays high until the packet is read: it makes up for a lost interrupt.
    const bool ready = !sending && digitalRead(PIN_LORA_IRQ);
    if (sending || (!ready && listening)) return 0;
    spi_bus::Lock lock;
    int length = 0;
    if (ready) {
      length = min<int>(chip.getPacketLength(), size);
      int state = chip.readData(bytes, length);
      bool checked = true;
      if (state == RADIOLIB_ERR_NONE) state = chip.getLoRaRxHeaderInfo(nullptr, &checked);
      rssi_ = chip.getRSSI();
      snr_ = chip.getSNR();
      const bool ok = state == RADIOLIB_ERR_NONE && checked && length > 0;
      if (!ok) length = 0;
      portENTER_CRITICAL(&statsMux);
      if (ok) {
        current.packets++;
        current.rssi = rssi_;
        current.snr = snr_;
      } else {
        current.errors++;
      }
      portEXIT_CRITICAL(&statsMux);
    }
    listen();
    return length;
  }

  bool startSendRaw(const uint8_t *bytes, int length) override {
    spi_bus::Lock lock;
    listening = false;
    sending = chip.startTransmit(bytes, length) == RADIOLIB_ERR_NONE;
    if (!sending) {
      log_e("SX1262: transmission refused");
      chip.finishTransmit();
      listen();
    }
    return sending;
  }

  bool isSendComplete() override { return digitalRead(PIN_LORA_IRQ); }

  void onSendFinished() override {
    spi_bus::Lock lock;
    chip.finishTransmit();
    sending = false;
    listen();
  }

  // Is someone transmitting right now? A preamble with nothing after it is a false detection.
  bool isReceiving() override {
    static constexpr uint32_t kPreambleMs = 200;
    static constexpr uint32_t kPacketMs = messaging::airtimeMs(MAX_TRANS_UNIT);
    spi_bus::Lock lock;
    const uint32_t flags = chip.getIrqFlags();
    const bool header = flags & RADIOLIB_SX126X_IRQ_HEADER_VALID;
    const bool active =
        (header || (flags & RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED)) && !(flags & RADIOLIB_SX126X_IRQ_HEADER_ERR);
    if (active && !activity_) activitySince_ = millis();
    activity_ = active && millis() - activitySince_ <= (header ? kPacketMs : kPreambleMs);
    if (!activity_ && (flags & kActivityFlags)) chip.clearIrqFlags(kActivityFlags);
    return activity_;
  }

  // Never called: messaging::Gate answers in their place.
  uint32_t getEstAirtimeFor(int length) override { return messaging::airtimeMs(length); }
  float packetScore(float, int) override { return 1; }
  bool isInRecvMode() const override { return !sending; }

  float getLastRSSI() const override { return rssi_; }
  float getLastSNR() const override { return snr_; }

  // Level heard between two packets. 0 if somebody is transmitting, or in case of trouble.
  int getNoiseFloor() const override {
    static constexpr int kSamples = 10;
    float samples[kSamples];
    for (float &sample : samples) {
      delay(1);  // also leaves the bus to the others
      spi_bus::Lock lock;
      if (!listening || (chip.getIrqFlags() & kActivityFlags)) return 0;
      sample = chip.getRSSI(false);
    }
    std::sort(samples, samples + kSamples);
    return lroundf(samples[kSamples / 2]);
  }

 private:
  float rssi_ = 0, snr_ = 0;
  bool activity_ = false;
  uint32_t activitySince_ = 0;
};

bool begin() {
  spi_bus::Lock lock;
  auto init = [](float tcxo) {
    return chip.begin(messaging::kFreqMhz, messaging::kBandwidthKhz, messaging::kSpreading, messaging::kCodingRate,
                      RADIOLIB_SX126X_SYNC_WORD_PRIVATE, messaging::kDefaultPower, messaging::kPreamble, tcxo);
  };
  int state = init(kTcxoVolts);
  if (state == RADIOLIB_ERR_SPI_CMD_FAILED || state == RADIOLIB_ERR_SPI_CMD_INVALID) state = init(0);
  if (state != RADIOLIB_ERR_NONE) {
    log_e("SX1262: error %d", state);
    return false;
  }
  chip.setDio2AsRfSwitch(true);
  // RadioLib limits the amplifier to 60 mA; it needs about 120 at 22 dBm.
  if (chip.setCurrentLimit(140) != RADIOLIB_ERR_NONE) log_e("SX1262: current limit refused");
  chip.setRxBoostedGainMode(true);
  chip.setPacketReceivedAction(onInterrupt);  // also used at the end of a transmission
  listen();
  if (!listening) log_e("SX1262: cannot listen");
  return listening;
}

hal::RadioStats stats() {
  portENTER_CRITICAL(&statsMux);
  const hal::RadioStats copy = current;
  portEXIT_CRITICAL(&statsMux);
  return copy;
}

mesh::Radio &driver() {
  static Driver instance;
  return instance;
}

void attach(TaskHandle_t waiting) { task = waiting; }

bool interruptPending() { return digitalRead(PIN_LORA_IRQ); }
bool deaf() { return !listening && !sending; }

bool setPower(int dbm) {
  spi_bus::Lock lock;
  chip.standby();
  const bool ok = chip.setOutputPower(dbm) == RADIOLIB_ERR_NONE;
  listen();
  return ok;
}

void noise(uint8_t *out, size_t size) {
  spi_bus::Lock lock;
  for (size_t i = 0; i < size; i++) out[i] = chip.randomByte();
  listen();
}

void setStress(bool on) {
  if (on) stressOps = stressErrors = 0;
  stress = on;
}

bool stressing() { return stress && !sending; }

void stressOnce() {
  spi_bus::Lock lock;
  if (chip.standby() != RADIOLIB_ERR_NONE) stressErrors++;
  listen();
  if (!listening) stressErrors++;
  stressOps += 2;
}

void stressCounters(uint32_t *ops, uint32_t *errors) {
  *ops = stressOps;
  *errors = stressErrors;
}

}  // namespace radio
