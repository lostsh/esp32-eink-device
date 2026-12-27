// Copyright (C) 2026 Yohann Vernhes
// SPDX-License-Identifier: GPL-3.0-or-later
#include "power.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <Wire.h>
#include <driver/ledc.h>
#include <driver/rtc_io.h>
#include <esp_ipc.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <lvgl.h>
#include <soc/gpio_struct.h>

#include "gps/service.h"
#include "hal.h"
#include "mesh/service.h"
#include "mesh_power.h"
#include "pins.h"
#include "rtc.h"
#include "spi_bus.h"
#include "touch.h"

extern "C" const uint8_t offImage0[], offImage1[], offImage2[], offImage3[];  // off_images.S

namespace power {

static bool meshListening() { return messaging::status().radio; }

static constexpr uint32_t kBootGraceMs = 30000;  // time to flash a board that would not sleep properly
static constexpr uint32_t kIdleMs = 1500;        // after the last touch
static constexpr uint32_t kRadioMs = 100;        // after a wake-up by the radio
static constexpr uint32_t kMaxSleepMs = 5000;    // guaranteed wake-up, also used to notice USB
static constexpr uint32_t kMinSleepMs = 20;
static constexpr uint32_t kOffWaitMs = 10000;
static constexpr uint32_t kReportMs = 30 * 60000;
static constexpr uint32_t kHourMs = 3600000;
static constexpr uint32_t kStableMs = 2 * 60000;
static constexpr uint8_t kMaxBoots = 3;  // before gps_service.cpp gives up the recording
static constexpr int kEmptyMv = 3300;
static constexpr uint64_t kOffCheckUs = 10 * 60 * 1000000ULL;

static constexpr uint32_t kMagic = 0x51EE9A5E;
RTC_NOINIT_ATTR static uint32_t sleepMark;  // kMagic during a light sleep
RTC_DATA_ATTR static uint32_t offMark;      // kMagic when deep sleep stands in for power-off

static Preferences prefs;
static bool sleepWanted = true;
static bool sleepCrashed = false;
static uint8_t boots = 0;  // in a row, each less than kStableMs after the previous one; 0: stable
static bool tooManyBoots = false;
static int offHours = 0;
static int offChoice = 0;
static bool usbSeen = true;
static uint32_t usbCheckedAt = 0;
static uint32_t awakeUntil = kBootGraceMs;
static uint32_t lastActivity = 0;
static uint64_t asleepUs = 0;
static Stats counts;
static uint32_t rejected = 0;
static bool reportDue = false;

struct WakePin {
  gpio_num_t pin;
  gpio_int_type_t level;
  uint32_t awakeMs;
  uint32_t *count;
};
static const WakePin kWakePins[] = {
    {static_cast<gpio_num_t>(PIN_TOUCH_INT), GPIO_INTR_LOW_LEVEL, kIdleMs, &counts.touch},
    {static_cast<gpio_num_t>(PIN_LORA_IRQ), GPIO_INTR_HIGH_LEVEL, kRadioMs, &counts.radio},
    {static_cast<gpio_num_t>(PIN_EXPANDER_INT), GPIO_INTR_LOW_LEVEL, kIdleMs, &counts.button},
    {static_cast<gpio_num_t>(PIN_BOOT), GPIO_INTR_LOW_LEVEL, kIdleMs, &counts.button},
};

// The interrupt pin of a sleeping touch panel is held low: it would wake the board at once.
static bool used(const WakePin &w) { return w.pin != PIN_TOUCH_INT || !touch::asleep(); }
static bool asserted(const WakePin &w) { return used(w) && gpio_get_level(w.pin) == (w.level == GPIO_INTR_HIGH_LEVEL); }

static void stayAwake(uint32_t ms) {
  const uint32_t until = millis() + ms;
  if (static_cast<int32_t>(until - awakeUntil) > 0) awakeUntil = until;
}

void activity() {
  lastActivity = millis();
  stayAwake(kIdleMs);
}

// --- Charger ----------------------------------------------------------------

static bool chargerRead(uint8_t reg, uint8_t *value) {
  Wire.beginTransmission(I2C_ADDR_CHARGER);
  Wire.write(reg);
  if (Wire.endTransmission() != 0 || Wire.requestFrom(I2C_ADDR_CHARGER, 1) != 1) return false;
  *value = Wire.read();
  return true;
}

static bool chargerWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(I2C_ADDR_CHARGER);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

// The BQ25896 VBUS pin is wired to the USB connector. REG0B: input source (bits 7-5)
// and input good (bit 2). When in doubt, assume USB is plugged in: the board stays reachable.
static bool vbusPresent() {
  uint8_t status;
  return !chargerRead(0x0B, &status) || (status & 0xE4);
}

bool usbPresent() {
  // Second witness: the frames a computer sends every millisecond.
  return HWCDC::isPlugged() || vbusPresent();
}

// 1 A at most from USB (REG00, bits 5-0). The BQ25896 goes back to 3.25 A each time it is
// plugged in, hence a regular check.
static void limitInput() {
  static constexpr uint8_t kLimit = (1000 - 100) / 50;
  uint8_t value;
  if (chargerRead(0x00, &value) && (value & 0x3F) != kLimit) chargerWrite(0x00, (value & 0xC0) | kLimit);
}

// Turns off the battery transistor (REG09, BATFET_DIS without delay). Without USB the board
// stops here; only the PWR button or plugging in USB turns it back on.
static void cutBattery() {
  uint8_t value;
  for (int i = 0; i < 3; i++) {
    if (chargerRead(0x09, &value) && chargerWrite(0x09, (value & ~0x08) | 0x20)) {
      delay(2000);
      chargerWrite(0x09, value & ~0x20);  // still here: the battery must be able to charge
      return;
    }
    delay(50);
  }
}

// --- Light sleep ------------------------------------------------------------

static bool wifiActive() {
  wifi_mode_t mode;
  return esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_NULL;
}

// Next timer of an app. Touch polling is separate: its pin does the waking.
static uint32_t nextTimerMs() {
  uint32_t next = UINT32_MAX;
  for (lv_timer_t *t = lv_timer_get_next(nullptr); t; t = lv_timer_get_next(t)) {
    bool input = false;
    for (lv_indev_t *i = lv_indev_get_next(nullptr); i; i = lv_indev_get_next(i)) input |= i->driver->read_timer == t;
    if (input || t->paused) continue;
    const uint32_t elapsed = lv_tick_elaps(t->last_run);
    next = LV_MIN(next, elapsed >= t->period ? 0 : t->period - elapsed);
  }
  return next;
}

// Possible sleep duration, 0 if something forbids it.
static uint32_t sleepBudget(bool busy) {
  if (busy || holds > 0 || static_cast<int32_t>(awakeUntil - millis()) > 0) return 0;
  if (lv_disp_get_inactive_time(nullptr) < kIdleMs || lv_disp_get_default()->inv_p) return 0;
  const uint32_t mesh = meshIdleMs();
  const int64_t alarmUs = esp_timer_get_next_alarm() - esp_timer_get_time();
  const uint32_t alarm = alarmUs <= 0 ? 0 : alarmUs / 1000 > UINT32_MAX ? UINT32_MAX : alarmUs / 1000;
  const uint32_t ms = LV_MIN(LV_MIN(kMaxSleepMs, mesh), LV_MIN(alarm, nextTimerMs()));
  if (ms < kMinSleepMs || wifiActive()) return 0;
  // A task is running on the other core: sleeping would freeze it mid-work.
  if (xTaskGetCurrentTaskHandleForCPU(0) != xTaskGetIdleTaskHandleForCPU(0)) return 0;
  return ms;
}

// The FreeRTOS counter stops during sleep: without catching up, the waits of the other tasks
// would last that much longer. Runs on core 0 so that its ready tasks start right away.
static void catchUpTicks(void *ticks) {
  xTaskCatchUpTicks(reinterpret_cast<uintptr_t>(ticks));
  vTaskSuspendAll();
  xTaskResumeAll();
}

static void lightSleep(uint32_t ms) {
  const uint32_t tickOffset = millis() - xTaskGetTickCount() * portTICK_PERIOD_MS;
  // Waking works on a level and shares its configuration with the edge interrupts: unless they are
  // disabled, a pin still active on wake-up would trap the CPU in the interrupt.
  uint32_t edge[4], enabled[4];
  for (int i = 0; i < 4; i++) {
    edge[i] = GPIO.pin[kWakePins[i].pin].int_type;
    enabled[i] = GPIO.pin[kWakePins[i].pin].int_ena;
    gpio_intr_disable(kWakePins[i].pin);
    if (used(kWakePins[i])) gpio_wakeup_enable(kWakePins[i].pin, kWakePins[i].level);
  }
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup(ms * 1000ULL);

  sleepMark = kMagic;
  const int64_t start = esp_timer_get_time();
  const esp_err_t err = esp_light_sleep_start();
  const int64_t slept = esp_timer_get_time() - start;
  sleepMark = 0;

  bool active[4];
  for (int i = 0; i < 4; i++) active[i] = asserted(kWakePins[i]);
  const uint32_t lost = millis() - xTaskGetTickCount() * portTICK_PERIOD_MS - tickOffset;
  if (static_cast<int32_t>(lost) > 0) esp_ipc_call_blocking(0, catchUpTicks, reinterpret_cast<void *>(lost));

  for (int i = 0; i < 4; i++) {
    const gpio_num_t pin = kWakePins[i].pin;
    gpio_wakeup_disable(pin);
    gpio_set_intr_type(pin, static_cast<gpio_int_type_t>(edge[i]));
    if (pin < 32)
      GPIO.status_w1tc = 1u << pin;
    else
      GPIO.status1_w1tc.intr_st = 1u << (pin - 32);
    if (enabled[i]) gpio_intr_enable(pin);
  }
  // The packet's edge went by during sleep: replay its interrupt.
  if (gpio_get_level(static_cast<gpio_num_t>(PIN_LORA_IRQ))) GPIO.status_w1ts = 1u << PIN_LORA_IRQ;

  if (err != ESP_OK)
    rejected++;
  else
    asleepUs += slept;
  bool byPin = false;
  for (int i = 0; i < 4; i++) {
    if (!active[i]) continue;
    byPin = true;
    if (err == ESP_OK) ++*kWakePins[i].count;
    stayAwake(kWakePins[i].awakeMs);
  }
  if (!byPin && err == ESP_OK) counts.timer++;
}

static void report() {
  const Stats s = stats();
  log_i("sleep: %u s of %u; wake-ups: touch %u, radio %u, buttons %u, timer %u; refused %u", s.asleepS, s.uptimeS,
        s.touch, s.radio, s.button, s.timer, rejected);
}

static void setBoots(uint8_t value) {
  if (value != boots) prefs.putUChar("boots", boots = value);
}

bool unstable() { return tooManyBoots; }

static void housekeeping() {
  static uint32_t resyncAt = 0, reportAt = 0;
  if (millis() >= kStableMs) setBoots(0);
  if (holds == 0 && millis() - resyncAt >= kHourMs) {  // never during a sync, which writes the RTC
    resyncAt = millis();
    rtc::resync();
  }
  if (reportDue && (usbSeen || millis() - reportAt >= kReportMs)) {
    reportAt = millis();
    reportDue = false;
    report();
  }
}

void idle(bool busy) {
  // A past deadline follows the present: beyond 25 days it would seem to be in the future.
  if (static_cast<int32_t>(awakeUntil - millis()) <= 0) awakeUntil = millis();
  housekeeping();
  spi_bus::idle();
  if (lv_disp_get_inactive_time(nullptr) < kIdleMs) lastActivity = millis();

  const uint32_t budget = sleepBudget(busy);
  const uint32_t listen = gps::idleMs();
  const uint32_t ms = listen < kMinSleepMs ? 0 : LV_MIN(budget, listen);
  // When plugged in, the board is only queried once per second.
  if (ms && sleepWanted && !sleepCrashed && !(usbSeen && millis() - usbCheckedAt < 1000)) {
    // SPI bus held for the duration of the sleep: no transaction can be cut in half.
    // The I2C bus is only used by loop(), or by a task holding a Hold.
    const spi_bus::TryLock bus;
    usbSeen = usbPresent();
    usbCheckedAt = millis();
    if (usbSeen) limitInput();
    if (bus && !usbSeen) {
      reportDue = true;
      lightSleep(ms);
      delay(2);
      return;
    }
  }
  // Awake with nothing to do: APB stays at 80 MHz, so SPI, I2C and timers are unaffected.
  // Rendering raises the frequency by itself (see begin).
  setCpuFrequencyMhz(budget ? 80 : 240);  // listening to the GPS does not need a fast CPU
  delay(5);
}

// --- Power-off --------------------------------------------------------------

const char *shouldTurnOff() {
  static uint32_t checkedAt = 0;
  static int low = 0;
  if (millis() - checkedAt < 60000) return nullptr;
  checkedAt = millis();
  const hal::Battery b = hal::battery();
  // Voltage rather than percentage: the gauge may not be configured for this battery.
  low = b.valid && b.milliamps <= 0 && b.millivolts > 2500 && b.millivolts < kEmptyMv ? low + 1 : 0;
  if (low < 3 && !(offHours && millis() - lastActivity > offHours * kHourMs)) return nullptr;
  if (usbPresent()) return nullptr;
  if (low >= 3) return "Battery empty: plug in USB";
  // The mesh radio must stay reachable, and a track must not be cut short.
  return holds > 0 || autoOffPaused() ? nullptr : "";
}

const char *autoOffPaused() {
  if (meshListening()) return "radio";
  return gps::status().track.state != gps::Recording::Idle ? "GPS" : nullptr;
}

const uint8_t *offImage(int index) {
  static const uint8_t *const kImages[kOffImages] = {offImage0, offImage1, offImage2, offImage3};
  return kImages[index];
}

[[noreturn]] static void deepSleep() {
  // Woken by BOOT (pin pulled to 3.3 V by R79). The timer checks whether USB was unplugged.
  offMark = kMagic;
  rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BOOT));
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_BOOT), 0);
  esp_sleep_enable_timer_wakeup(kOffCheckUs);
  gpio_deep_sleep_hold_en();
  esp_deep_sleep_start();
  for (;;) {
  }
}

// Waits for writes and the radio, then blocks any new access to the bus.
static void settle() {
  setBoots(0);
  gps::flush();
  messaging::flush();
  const uint32_t start = millis();
  while ((holds > 0 || meshIdleMs() == 0) && millis() - start < kOffWaitMs) delay(20);
  messaging::flush();  // acknowledgements received while waiting; before the SPI lock, which the mesh task may be
                       // waiting for
  log_i("stopping, %d task(s) still active", holds.load());
  report();
  // Never released: no task can start a write any more.
  static spi_bus::Lock *forever = new spi_bus::Lock;
  (void)forever;
  SD.end();
}

void restart() {
  settle();
  ESP.restart();
}

void off() {
  gps::stop();  // unlike a restart, this ends the recording
  settle();
  ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);

  delay(500);  // the panel finishes discharging its voltages
  if (!vbusPresent()) cutBattery();
  // Still powered: USB plugged in, or the cut was refused.
  touch::sleep();
  spi_bus::cutRail();
  gpio_hold_en(static_cast<gpio_num_t>(PIN_LORA_RST));
  while (digitalRead(PIN_BOOT) == LOW) delay(10);  // otherwise it wakes immediately
  deepSleep();
}

void resumeOff() {
  if (offMark == kMagic && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) {
    gpio_deep_sleep_hold_dis();  // frees the I2C bus; radio and touch keep their own hold
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    if (!vbusPresent()) cutBattery();
    deepSleep();
  }
  offMark = 0;
  gpio_deep_sleep_hold_dis();
  gpio_hold_dis(static_cast<gpio_num_t>(PIN_TOUCH_RST));
  gpio_hold_dis(static_cast<gpio_num_t>(PIN_LORA_RST));
  rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BOOT));
}

// --- Settings and state -----------------------------------------------------

bool autoSleep() { return sleepWanted; }
void setAutoSleep(bool on) {
  sleepWanted = on;
  sleepCrashed = false;
  prefs.putBool("sleep", on);
}

bool maySleepAlone() { return sleepWanted && holds == 0 && !usbPresent(); }

int offImageChoice() { return offChoice; }
void setOffImageChoice(int index) {
  offChoice = index;
  prefs.putUChar("off_image", index);
}

int autoOffHours() { return offHours; }
void setAutoOffHours(int hours) {
  offHours = hours;
  prefs.putUChar("off_hours", hours);
}

Stats stats() {
  Stats s = counts;
  s.asleepS = asleepUs / 1000000;
  s.uptimeS = esp_timer_get_time() / 1000000;
  if (!sleepWanted)
    s.blocked = "off";
  else if (sleepCrashed)
    s.blocked = "off after a crash";
  else if (usbPresent())
    s.blocked = "paused, USB plugged in";
  return s;
}

void begin() {
  prefs.begin("power");
  sleepWanted = prefs.getBool("sleep", true);
  offHours = prefs.getUChar("off_hours", 0);
  offChoice = constrain(prefs.getUChar("off_image", 0), 0, kOffImages - 1);

  boots = prefs.getUChar("boots", 0);
  setBoots(LV_MIN(boots + 1, kMaxBoots));
  tooManyBoots = boots == kMaxBoots;
  if (tooManyBoots) log_e("several restarts in a row: the hike and the dashboard are not read");

  const esp_reset_reason_t reason = esp_reset_reason();
  const bool crash = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
                     reason == ESP_RST_WDT || reason == ESP_RST_BROWNOUT;
  sleepCrashed = crash && sleepMark == kMagic;
  sleepMark = 0;
  if (sleepCrashed)
    log_e("restart during sleep (reason %d): sleep disabled until the next boot", reason);
  else
    log_i("boot, reason %d", reason);

  pinMode(PIN_BOOT, INPUT_PULLUP);
  pinMode(PIN_EXPANDER_INT, INPUT_PULLUP);
  // The PSRAM shares the flash power supply: cutting it would erase the screen and the apps.
  esp_sleep_pd_config(ESP_PD_DOMAIN_VDDSDIO, ESP_PD_OPTION_ON);
  // The CPU drives the panel line by line: full speed while rendering.
  if (lv_disp_t *disp = lv_disp_get_default())
    disp->driver->render_start_cb = [](lv_disp_drv_t *) { setCpuFrequencyMhz(240); };
  limitInput();
}

}  // namespace power
