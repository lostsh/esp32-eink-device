#include "radio.h"

#include <Arduino.h>
#include <RadioLib.h>

#include <atomic>

#include "pins.h"
#include "spi_bus.h"

namespace radio {

// Réglages par défaut de MeshCore (platformio.ini amont).
static constexpr float kFreqMhz = 869.618;
static constexpr float kBandwidthKhz = 62.5;
static constexpr uint8_t kSpreading = 8;
static constexpr uint8_t kCodingRate = 5;
static constexpr int8_t kPowerDbm = 14;
static constexpr uint16_t kPreamble = 16;
static constexpr float kTcxoVolts = 2.4;

static SX1262 chip = new Module(PIN_LORA_CS, PIN_LORA_IRQ, PIN_LORA_RST, PIN_LORA_BUSY, SPI);
static TaskHandle_t task;
static portMUX_TYPE statsMux = portMUX_INITIALIZER_UNLOCKED;
static hal::RadioStats current;
static bool listening = false;  // protégé par spi_bus::Lock
static std::atomic<bool> stress{false};
static std::atomic<uint32_t> stressOps{0}, stressErrors{0};

static void IRAM_ATTR onPacket() {
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(task, &woken);
  portYIELD_FROM_ISR(woken);
}

static void receiveOne() {
  uint8_t data[256];
  float rssi, snr;
  int state;
  {
    spi_bus::Lock lock;
    state = chip.readData(data, chip.getPacketLength());
    rssi = chip.getRSSI();
    snr = chip.getSNR();
    listening = chip.startReceive() == RADIOLIB_ERR_NONE;
  }
  portENTER_CRITICAL(&statsMux);
  if (state == RADIOLIB_ERR_NONE) {
    current.packets++;
    current.rssi = rssi;
    current.snr = snr;
  } else {
    current.errors++;
  }
  portEXIT_CRITICAL(&statsMux);
}

static void stressOnce() {
  spi_bus::Lock lock;
  if (chip.standby() != RADIOLIB_ERR_NONE) stressErrors++;
  listening = chip.startReceive() == RADIOLIB_ERR_NONE;
  if (!listening) stressErrors++;
  stressOps += 2;
}

static void resumeListening() {
  spi_bus::Lock lock;
  if (!listening) listening = chip.startReceive() == RADIOLIB_ERR_NONE;
}

static void run(void *) {
  for (;;) {
    if (stress) {
      stressOnce();
      vTaskDelay(1);
    } else if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500)) || digitalRead(PIN_LORA_IRQ)) {
      // La ligne reste haute tant que le paquet n'est pas lu : elle rattrape une interruption perdue.
      receiveOne();
    } else {
      resumeListening();
    }
  }
}

bool begin() {
  spi_bus::Lock lock;
  auto init = [](float tcxo) {
    return chip.begin(kFreqMhz, kBandwidthKhz, kSpreading, kCodingRate, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, kPowerDbm,
                      kPreamble, tcxo);
  };
  int state = init(kTcxoVolts);
  if (state == RADIOLIB_ERR_SPI_CMD_FAILED || state == RADIOLIB_ERR_SPI_CMD_INVALID) state = init(0);
  if (state != RADIOLIB_ERR_NONE) {
    log_e("SX1262 : erreur %d", state);
    return false;
  }
  chip.setDio2AsRfSwitch(true);
  chip.setRxBoostedGainMode(true);

  xTaskCreatePinnedToCore(run, "radio", 4096, nullptr, 5, &task, 0);
  chip.setPacketReceivedAction(onPacket);
  state = chip.startReceive();
  listening = state == RADIOLIB_ERR_NONE;
  if (state != RADIOLIB_ERR_NONE) log_e("SX1262 : écoute impossible, erreur %d", state);
  return state == RADIOLIB_ERR_NONE;
}

hal::RadioStats stats() {
  portENTER_CRITICAL(&statsMux);
  const hal::RadioStats copy = current;
  portEXIT_CRITICAL(&statsMux);
  return copy;
}

void setStress(bool on) {
  if (on) stressOps = stressErrors = 0;
  stress = on;
}

void stressCounters(uint32_t *ops, uint32_t *errors) {
  *ops = stressOps;
  *errors = stressErrors;
}

}  // namespace radio
