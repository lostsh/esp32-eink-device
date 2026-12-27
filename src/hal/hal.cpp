// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hal.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <Wire.h>
#include <driver/ledc.h>
#include <lvgl.h>

#include <atomic>

extern "C" {
#include <board/pca9555.h>
void esp_sleep_periph_use_8m(bool use);  // private in IDF 4.4, used by its LEDC driver
}
#define XPOWERS_CHIP_BQ25896
#include <XPowersLib.h>

#include "config.h"
#include "display.h"
#include "pins.h"
#include "power.h"
#include "radio.h"
#include "rtc.h"
#include "spi_bus.h"
#include "touch.h"

namespace hal {

static Status st;
static XPowersPPM charger;
static Preferences prefs;
static int backlightLevel = 0;

static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// --- Battery --------------------------------------------------------------

// Deliberately read-only: LilyGo's library reprograms the gauge at every init.
static bool gaugeRead(uint8_t reg, uint16_t *value) {
  for (int attempt = 0; attempt < 2; attempt++) {
    delayMicroseconds(100);  // the gauge needs 66 µs of free bus between two exchanges
    Wire.beginTransmission(I2C_ADDR_GAUGE);
    Wire.write(reg);
    if (Wire.endTransmission() != 0) continue;
    delayMicroseconds(100);
    if (Wire.requestFrom(I2C_ADDR_GAUGE, 2) != 2) continue;
    const uint8_t lo = Wire.read();
    *value = lo | (Wire.read() << 8);
    return true;
  }
  return false;
}

Battery battery() {
  Battery b;
  uint16_t mv, ma, soc;
  if (!st.gauge || !gaugeRead(0x08, &mv) || !gaugeRead(0x0C, &ma) || !gaugeRead(0x2C, &soc)) return b;
  b.valid = true;
  b.millivolts = mv;
  b.milliamps = static_cast<int16_t>(ma);
  b.percent = soc > 100 ? 100 : soc;
  return b;
}

static bool chargerBegin() {
  if (!charger.init(Wire, PIN_I2C_SDA, PIN_I2C_SCL, BQ25896_SLAVE_ADDRESS)) return false;
  // After reset the BQ25896 charges at 2 A: too much for a 1500 mAh cell.
  charger.setChargeTargetVoltage(4208);
  charger.setPrechargeCurr(64);
  charger.setChargerConstantCurr(1024);
  return true;
}

// --- SD card --------------------------------------------------------------

static bool sdBegin() {
  spi_bus::Lock lock;
  // After a plain reset the card stays powered and may refuse the first attempt.
  if (!SD.begin(PIN_SD_CS, SPI, 20000000)) {
    SD.end();
    delay(100);
    if (!SD.begin(PIN_SD_CS, SPI, 20000000)) return false;
  }
  if (SD.cardType() == CARD_NONE) return false;
  st.sdSizeMb = SD.cardSize() / (1024 * 1024);
  st.sdStarts++;
  return true;
}

// The library only starts a card once: removed, or without power for a moment in a jolt, it would never answer again.
bool mountSd() {
  if (st.sd) {
    spi_bus::Lock lock;
    if (SD.open("/")) return true;
    if (power::holds > 0) return false;  // a task may have a file open
    log_e("SD card: no answer, started again");
    SD.end();
  }
  return st.sd = sdBegin();
}

// --- Bus test -------------------------------------------------------------

static constexpr char kTestPath[] = "/.bustest";
static constexpr size_t kChunk = 4096;
static constexpr int kChunks = 128;
static std::atomic<uint8_t> testState{BusTest::Idle};
static std::atomic<uint32_t> testSdErrors{0}, testMillis{0};

static void fillPattern(uint8_t *buf, int chunk) {
  for (size_t i = 0; i < kChunk; i++) buf[i] = static_cast<uint8_t>(i * 31 + chunk * 7);
}

static uint32_t sdPass(uint8_t *expected, uint8_t *actual, bool write) {
  uint32_t errors = 0;
  File f;
  {
    spi_bus::Lock lock;
    f = SD.open(kTestPath, write ? FILE_WRITE : FILE_READ);
  }
  if (!f) return kChunks;
  for (int i = 0; i < kChunks; i++) {
    fillPattern(expected, i);
    size_t n;
    {
      spi_bus::Lock lock;
      n = write ? f.write(expected, kChunk) : f.read(actual, kChunk);
    }
    if (n != kChunk || (!write && memcmp(expected, actual, kChunk) != 0)) errors++;
    vTaskDelay(1);
  }
  spi_bus::Lock lock;
  f.close();
  return errors;
}

static void busTestTask(void *) {
  power::holds++;  // not power::Hold: vTaskDelete() would not destroy it
  const uint32_t start = millis();
  auto *buf = static_cast<uint8_t *>(ps_malloc(kChunk * 2));
  uint32_t errors = kChunks;
  if (buf) {
    radio::setStress(true);
    errors = sdPass(buf, buf + kChunk, true);
    errors += sdPass(buf, buf + kChunk, false);
    radio::setStress(false);
    spi_bus::Lock lock;
    SD.remove(kTestPath);
  }
  free(buf);
  uint32_t ops, radioErrors;
  radio::stressCounters(&ops, &radioErrors);
  testSdErrors = errors;
  testMillis = millis() - start;
  testState = (errors == 0 && radioErrors == 0 && ops > 0) ? BusTest::Passed : BusTest::Failed;
  log_i("SPI test: %u SD errors, %u/%u radio errors, %u ms", errors, radioErrors, ops, millis() - start);
  power::holds--;
  vTaskDelete(nullptr);
}

bool startBusTest() {
  if (!st.sd || !st.radio || testState == BusTest::Running) return false;
  testState = BusTest::Running;
  if (xTaskCreatePinnedToCore(busTestTask, "bustest", 6144, nullptr, 2, nullptr, 1) != pdPASS) {
    testState = BusTest::Failed;
    return false;
  }
  return true;
}

BusTest busTest() {
  BusTest t;
  t.state = static_cast<BusTest::State>(testState.load());
  t.sdErrors = testSdErrors;
  t.millis = testMillis;
  radio::stressCounters(&t.radioOps, &t.radioErrors);
  return t;
}

// --- Miscellaneous --------------------------------------------------------

RadioStats radioStats() { return radio::stats(); }

static bool wantRadio = true;
bool radioWanted() { return wantRadio; }
void setRadio(bool on) {
  prefs.putBool("radio", on);
  power::restart();
}

static bool backlightPaused = false;

static void applyBacklight() {
  static constexpr uint8_t kDuty[] = {0, 50, 100, 230};
  const int level = backlightPaused ? 0 : backlightLevel;
  ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, kDuty[level]);
  ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
  // The PWM oscillator only stays on in light sleep when the light is in use.
  esp_sleep_periph_use_8m(level > 0);
}

static void backlightBegin() {
  // Internal RC clock rather than APB: the PWM keeps running during light sleep.
  ledc_timer_config_t timer = {};
  timer.speed_mode = LEDC_LOW_SPEED_MODE;
  timer.timer_num = LEDC_TIMER_0;
  timer.duty_resolution = LEDC_TIMER_8_BIT;
  timer.freq_hz = 1000;  // maximum recommended for the PT4103
  timer.clk_cfg = LEDC_USE_RTC8M_CLK;
  ledc_channel_config_t channel = {};
  channel.gpio_num = PIN_BACKLIGHT;
  channel.speed_mode = LEDC_LOW_SPEED_MODE;
  channel.channel = LEDC_CHANNEL_0;
  channel.timer_sel = LEDC_TIMER_0;
  if (ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK)
    log_e("cannot start the front light PWM");
  applyBacklight();
}

int backlight() { return backlightLevel; }

void pauseBacklight(bool paused) {
  backlightPaused = paused;
  applyBacklight();
}

void setBacklight(int level) {
  backlightLevel = constrain(level, 0, 3);
  applyBacklight();
  prefs.putUChar("backlight", backlightLevel);
}

void requestQualityRefresh() { display::requestQuality(); }
void requestCleanRefresh() { display::requestClean(); }

// --- Side button (S3) -----------------------------------------------------

static bool shortPress = false, longPress = false;

static void pollButton() {
  static constexpr uint32_t kPollMs = 50;
  const uint32_t longMs = touch::asleep() ? 1000 : 1500;
  static uint32_t lastPoll = 0, downAt = 0;
  static bool down = false, consumed = false;
  if (!st.expander || millis() - lastPoll < kPollMs) return;
  lastPoll = millis();
  Wire.beginTransmission(I2C_ADDR_PCA9535);
  Wire.write(1);  // port 1 inputs; reading them also releases the interrupt line
  if (Wire.endTransmission() != 0 || Wire.requestFrom(I2C_ADDR_PCA9535, 1) != 1) return;
  const bool low = !(Wire.read() & (PCA_PIN_PC12 >> 8));
  if (low) power::activity();
  if (low && !down) {
    downAt = millis();
    consumed = false;
  } else if (low && !consumed && millis() - downAt >= longMs) {
    longPress = consumed = true;
  } else if (!low && down && !consumed) {
    shortPress = true;
  }
  down = low;
}

bool homePressed() { return touch::homePressed(); }

bool sidePressed() {
  pollButton();
  const bool pressed = shortPress;
  shortPress = false;
  return pressed;
}

bool homeHeld() {
  pollButton();
  const bool held = longPress;
  longPress = false;
  return held;
}

bool sleepTouch() {
  const bool asleep = touch::doze();
  if (asleep) log_i("touch screen asleep, the side button wakes it");
  return asleep;
}
void wakeTouch() {
  touch::wake();
  log_i("touch screen awake");
}

uint32_t freeHeap() { return ESP.getFreeHeap(); }
uint32_t freePsram() { return ESP.getFreePsram(); }

const Status &status() { return st; }

void begin() {
  prefs.begin("core");
  backlightLevel = constrain(prefs.getUChar("backlight", 0), 0, 3);
  backlightBegin();
  wantRadio = prefs.getBool("radio", true);

  spi_bus::begin();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  lv_init();

  st.expander = i2cPresent(I2C_ADDR_PCA9535);
  st.rtc = i2cPresent(I2C_ADDR_RTC);
  st.gauge = i2cPresent(I2C_ADDR_GAUGE);
  rtc::begin();
  st.charger = chargerBegin();

  // epdiy drives the expander and aborts the program when it is missing.
  // Its init also powers the 3.3 V rail shared by LoRa and GPS (IO0_0).
  if (!psramFound())
    log_e("PSRAM missing");
  else if (st.expander)
    st.display = display::begin();
  // epdiy reconfigures the I2C bus and brings the time a chip may stretch the clock down to
  // 0.1 ms. The gauge sometimes exceeds it: "i2cRead returned Error 263".
  i2c_set_timeout(I2C_NUM_0, 22);  // 2^22 cycles at 40 MHz: 105 ms, the hardware maximum
  st.touch = touch::begin();
  delay(20);
  if (wantRadio)
    st.radio = radio::begin();
  else
    spi_bus::disableRadio();
  st.sd = sdBegin();
  if (st.sd && st.display) {
    Config config;
    readConfig(config);
    display::setVcom(config.vcomMv);
  }

  uint16_t capacity = 0;
  if (st.gauge) gaugeRead(0x3C, &capacity);
  log_i("gauge configured for %u mAh (battery: 1500)", capacity);
  log_i("expander=%d display=%d touch=%s rtc=%d gauge=%d charger=%d radio=%d sd=%d (%u MB)", st.expander, st.display,
        st.touch ? st.touch : "none", st.rtc, st.gauge, st.charger, st.radio, st.sd, st.sdSizeMb);
  power::begin();
}

}  // namespace hal
