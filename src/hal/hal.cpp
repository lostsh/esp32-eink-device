#include "hal.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <Wire.h>
#include <lvgl.h>

#include <atomic>

extern "C" {
#include <board/pca9555.h>
}
#define XPOWERS_CHIP_BQ25896
#include <XPowersLib.h>

#include "config.h"
#include "display.h"
#include "pins.h"
#include "radio.h"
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

// --- Batterie -------------------------------------------------------------

// Lecture seule volontaire : la bibliothèque LilyGo reprogramme la jauge à chaque init.
static bool gaugeRead(uint8_t reg, uint16_t *value) {
  Wire.beginTransmission(I2C_ADDR_GAUGE);
  Wire.write(reg);
  if (Wire.endTransmission() != 0 || Wire.requestFrom(I2C_ADDR_GAUGE, 2) != 2) return false;
  const uint8_t lo = Wire.read();
  *value = lo | (Wire.read() << 8);
  return true;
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
  // Au reset, le BQ25896 charge à 2 A : trop pour une cellule de 1500 mAh.
  // Sans limite d'entrée, il tirerait jusqu'à 3,25 A sur l'USB.
  charger.setInputCurrentLimit(1000);
  charger.setChargeTargetVoltage(4208);
  charger.setPrechargeCurr(64);
  charger.setChargerConstantCurr(1024);
  return true;
}

// --- Carte SD -------------------------------------------------------------

static bool sdBegin() {
  spi_bus::Lock lock;
  // Après un simple reset, la carte reste alimentée et peut refuser le premier essai.
  if (!SD.begin(PIN_SD_CS, SPI, 20000000)) {
    SD.end();
    delay(100);
    if (!SD.begin(PIN_SD_CS, SPI, 20000000)) return false;
  }
  if (SD.cardType() == CARD_NONE) return false;
  st.sdSizeMb = SD.cardSize() / (1024 * 1024);
  return true;
}

// --- Test de bus ----------------------------------------------------------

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
  log_i("test SPI : %u erreurs SD, %u/%u erreurs radio, %u ms", errors, radioErrors, ops, millis() - start);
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

// --- Divers ---------------------------------------------------------------

RadioStats radioStats() { return radio::stats(); }

static void applyBacklight() {
  static constexpr uint8_t kDuty[] = {0, 50, 100, 230};
  analogWrite(PIN_BACKLIGHT, kDuty[backlightLevel]);
}

int backlight() { return backlightLevel; }

void setBacklight(int level) {
  backlightLevel = constrain(level, 0, 3);
  applyBacklight();
  prefs.putUChar("backlight", backlightLevel);
}

void requestQualityRefresh() { display::requestQuality(); }
void requestCleanRefresh() { display::requestClean(); }

bool homePressed() {
  bool pressed = touch::homePressed();
  static int lowReads = 0;
  static uint32_t lastPoll = 0;
  if (st.expander && millis() - lastPoll >= 50) {
    lastPoll = millis();
    // Une lecture I2C ratée renvoie 0, comme un appui : il en faut deux de suite.
    const bool low = !(pca9555_read_input(I2C_NUM_0, 1) & (PCA_PIN_PC12 >> 8));
    lowReads = low ? LV_MIN(lowReads + 1, 3) : 0;
    pressed |= lowReads == 2;
  }
  return pressed;
}

uint32_t freeHeap() { return ESP.getFreeHeap(); }
uint32_t freePsram() { return ESP.getFreePsram(); }

const Status &status() { return st; }

void begin() {
  prefs.begin("core");
  backlightLevel = constrain(prefs.getUChar("backlight", 0), 0, 3);
  analogWriteFrequency(1000);  // maximum conseillé pour le PT4103
  applyBacklight();

  spi_bus::begin();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  lv_init();

  st.expander = i2cPresent(I2C_ADDR_PCA9535);
  st.rtc = i2cPresent(I2C_ADDR_RTC);
  st.gauge = i2cPresent(I2C_ADDR_GAUGE);
  st.charger = chargerBegin();

  // epdiy pilote l'expandeur et abandonne le programme s'il est absent.
  // Son init met aussi sous tension le rail 3,3 V commun LoRa/GPS (IO0_0).
  if (!psramFound()) log_e("PSRAM absente");
  else if (st.expander) st.display = display::begin();
  st.touch = touch::begin();
  delay(20);
  st.radio = radio::begin();
  st.sd = sdBegin();
  if (st.sd && st.display) {
    Config config;
    readConfig(config);
    display::setVcom(config.vcomMv);
  }

  uint16_t capacity = 0;
  if (st.gauge) gaugeRead(0x3C, &capacity);
  log_i("jauge réglée pour %u mAh (batterie : 1500)", capacity);
  log_i("expandeur=%d écran=%d tactile=%s rtc=%d jauge=%d chargeur=%d radio=%d sd=%d (%u Mo)", st.expander, st.display,
        st.touch ? st.touch : "aucun", st.rtc, st.gauge, st.charger, st.radio, st.sd, st.sdSizeMb);
}

}  // namespace hal
