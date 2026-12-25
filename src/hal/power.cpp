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

#include "gps.h"
#include "hal.h"
#include "pins.h"
#include "rtc.h"
#include "spi_bus.h"
#include "touch.h"

// Fournis par la messagerie mesh, absente de certaines versions du firmware.
// meshIdleMs() : délai avant sa prochaine échéance, 0 si elle travaille, UINT32_MAX si elle n'en a pas.
#if __has_include("mesh_power.h") && __has_include("mesh/service.h")
#include "mesh/service.h"
#include "mesh_power.h"
static bool meshListening() { return messaging::status().radio; }
static void meshFlush() { messaging::flush(); }
#else
static uint32_t meshIdleMs() { return UINT32_MAX; }
static bool meshListening() { return false; }
static void meshFlush() {}
#endif

extern const uint8_t offImage0[] asm("_binary_data_off_0_bin_start");
extern const uint8_t offImage1[] asm("_binary_data_off_1_bin_start");
extern const uint8_t offImage2[] asm("_binary_data_off_2_bin_start");
extern const uint8_t offImage3[] asm("_binary_data_off_3_bin_start");

namespace power {

static constexpr uint32_t kBootGraceMs = 30000;  // le temps de flasher une carte qui dormirait mal
static constexpr uint32_t kIdleMs = 1500;        // après le dernier appui
static constexpr uint32_t kRadioMs = 100;        // après un réveil par la radio
static constexpr uint32_t kMaxSleepMs = 5000;    // réveil garanti, qui sert aussi à voir l'USB arriver
static constexpr uint32_t kMinSleepMs = 20;
static constexpr uint32_t kOffWaitMs = 10000;
static constexpr uint32_t kReportMs = 30 * 60000;
static constexpr uint32_t kHourMs = 3600000;
static constexpr int kEmptyMv = 3300;
static constexpr uint64_t kOffCheckUs = 10 * 60 * 1000000ULL;

static constexpr uint32_t kMagic = 0x51EE9A5E;
RTC_NOINIT_ATTR static uint32_t sleepMark;  // vaut kMagic pendant une veille légère
RTC_DATA_ATTR static uint32_t offMark;      // vaut kMagic si la veille profonde remplace l'extinction

static Preferences prefs;
static bool sleepWanted = true;
static bool sleepCrashed = false;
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

static bool asserted(const WakePin &w) { return gpio_get_level(w.pin) == (w.level == GPIO_INTR_HIGH_LEVEL); }

static void stayAwake(uint32_t ms) {
  const uint32_t until = millis() + ms;
  if (static_cast<int32_t>(until - awakeUntil) > 0) awakeUntil = until;
}

void activity() {
  lastActivity = millis();
  stayAwake(kIdleMs);
}

// --- Chargeur ---------------------------------------------------------------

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

// La broche VBUS du BQ25896 est reliée au connecteur USB. REG0B : source d'entrée (bits 7-5)
// et entrée valide (bit 2). Dans le doute, on suppose l'USB branché : la carte reste joignable.
static bool vbusPresent() {
  uint8_t status;
  return !chargerRead(0x0B, &status) || (status & 0xE4);
}

bool usbPresent() {
  // Second témoin : les trames qu'un ordinateur envoie chaque milliseconde.
  return HWCDC::isPlugged() || vbusPresent();
}

// 1 A au plus sur l'USB (REG00, bits 5-0). Le BQ25896 revient à 3,25 A à chaque branchement,
// d'où une vérification régulière.
static void limitInput() {
  static constexpr uint8_t kLimit = (1000 - 100) / 50;
  uint8_t value;
  if (chargerRead(0x00, &value) && (value & 0x3F) != kLimit) chargerWrite(0x00, (value & 0xC0) | kLimit);
}

// Coupe le transistor de la batterie (REG09, BATFET_DIS sans délai). Sans USB, la carte
// s'arrête ici ; seuls le bouton PWR et le branchement de l'USB la rallument.
static void cutBattery() {
  uint8_t value;
  for (int i = 0; i < 3; i++) {
    if (chargerRead(0x09, &value) && chargerWrite(0x09, (value & ~0x08) | 0x20)) {
      delay(2000);
      chargerWrite(0x09, value & ~0x20);  // toujours là : la batterie doit pouvoir charger
      return;
    }
    delay(50);
  }
}

// --- Veille légère ----------------------------------------------------------

static bool wifiActive() {
  wifi_mode_t mode;
  return esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_NULL;
}

// Prochain minuteur d'une app. La lecture du tactile est à part : c'est la broche qui réveille.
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

// Durée de veille possible, 0 si quelque chose l'interdit.
static uint32_t sleepBudget(bool busy) {
  if (busy || holds > 0 || static_cast<int32_t>(awakeUntil - millis()) > 0) return 0;
  if (lv_disp_get_inactive_time(nullptr) < kIdleMs || lv_disp_get_default()->inv_p) return 0;
  const uint32_t mesh = meshIdleMs();
  const int64_t alarmUs = esp_timer_get_next_alarm() - esp_timer_get_time();
  const uint32_t alarm = alarmUs <= 0 ? 0 : alarmUs / 1000 > UINT32_MAX ? UINT32_MAX : alarmUs / 1000;
  const uint32_t ms = LV_MIN(LV_MIN(kMaxSleepMs, mesh), LV_MIN(alarm, nextTimerMs()));
  if (ms < kMinSleepMs || wifiActive()) return 0;
  // Une tâche tourne sur l'autre cœur : la veille la figerait au milieu de son travail.
  if (xTaskGetCurrentTaskHandleForCPU(0) != xTaskGetIdleTaskHandleForCPU(0)) return 0;
  return ms;
}

// Le compteur de FreeRTOS s'arrête en veille : sans rattrapage, les attentes des autres tâches
// s'allongeraient d'autant. Exécuté sur le cœur 0 pour que ses tâches prêtes démarrent aussitôt.
static void catchUpTicks(void *ticks) {
  xTaskCatchUpTicks(reinterpret_cast<uintptr_t>(ticks));
  vTaskSuspendAll();
  xTaskResumeAll();
}

static void lightSleep(uint32_t ms) {
  const uint32_t tickOffset = millis() - xTaskGetTickCount() * portTICK_PERIOD_MS;
  // Le réveil se fait sur un niveau et partage sa configuration avec les interruptions sur front :
  // sans les couper, la broche encore active au réveil bloquerait le processeur dans l'interruption.
  uint32_t edge[4], enabled[4];
  for (int i = 0; i < 4; i++) {
    edge[i] = GPIO.pin[kWakePins[i].pin].int_type;
    enabled[i] = GPIO.pin[kWakePins[i].pin].int_ena;
    gpio_intr_disable(kWakePins[i].pin);
    gpio_wakeup_enable(kWakePins[i].pin, kWakePins[i].level);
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
    if (pin < 32) GPIO.status_w1tc = 1u << pin;
    else GPIO.status1_w1tc.intr_st = 1u << (pin - 32);
    if (enabled[i]) gpio_intr_enable(pin);
  }
  // Le front du paquet est passé pendant la veille : on rejoue son interruption.
  if (gpio_get_level(static_cast<gpio_num_t>(PIN_LORA_IRQ))) GPIO.status_w1ts = 1u << PIN_LORA_IRQ;

  if (err != ESP_OK) rejected++;
  else asleepUs += slept;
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
  log_i("veille : %u s sur %u ; réveils : tactile %u, radio %u, boutons %u, minuterie %u ; refus %u", s.asleepS,
        s.uptimeS, s.touch, s.radio, s.button, s.timer, rejected);
}

static void housekeeping() {
  static uint32_t resyncAt = 0, reportAt = 0;
  if (holds == 0 && millis() - resyncAt >= kHourMs) {  // jamais pendant une synchro, qui écrit la RTC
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
  // Une échéance passée suit le présent : au-delà de 25 jours, elle paraîtrait à venir.
  if (static_cast<int32_t>(awakeUntil - millis()) <= 0) awakeUntil = millis();
  housekeeping();
  spi_bus::idle();
  if (lv_disp_get_inactive_time(nullptr) < kIdleMs) lastActivity = millis();

  const uint32_t ms = sleepBudget(busy);
  // Branchée, la carte n'est réinterrogée qu'une fois par seconde.
  if (ms && sleepWanted && !sleepCrashed && !(usbSeen && millis() - usbCheckedAt < 1000)) {
    // Bus SPI pris le temps de la veille : aucune transaction ne peut être coupée en deux.
    // Le bus I2C n'est utilisé que par loop(), ou par une tâche qui tient un Hold.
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
  // Éveillée sans rien à faire : l'APB reste à 80 MHz, donc SPI, I2C et minuteries ne changent pas.
  // Le rendu remonte la fréquence de lui-même (voir begin).
  setCpuFrequencyMhz(ms ? 80 : 240);
  delay(5);
}

// --- Extinction -------------------------------------------------------------

const char *shouldTurnOff() {
  static uint32_t checkedAt = 0;
  static int low = 0;
  if (millis() - checkedAt < 60000) return nullptr;
  checkedAt = millis();
  const hal::Battery b = hal::battery();
  // La tension plutôt que le pourcentage : la jauge n'est pas forcément réglée pour cette batterie.
  low = b.valid && b.milliamps <= 0 && b.millivolts > 2500 && b.millivolts < kEmptyMv ? low + 1 : 0;
  if (low < 3 && !(offHours && millis() - lastActivity > offHours * kHourMs)) return nullptr;
  if (usbPresent()) return nullptr;
  if (low >= 3) return "Batterie vide : brancher l'USB";
  // Tant que la radio mesh écoute, elle doit rester joignable.
  return holds > 0 || autoOffPaused() ? nullptr : "";
}

bool autoOffPaused() { return meshListening(); }

const uint8_t *offImage(int index) {
  static const uint8_t *const kImages[kOffImages] = {offImage0, offImage1, offImage2, offImage3};
  return kImages[index];
}

[[noreturn]] static void deepSleep() {
  // Réveil par BOOT (broche tirée à 3,3 V par R79). Le minuteur vérifie si l'USB a été retiré.
  offMark = kMagic;
  rtc_gpio_deinit(static_cast<gpio_num_t>(PIN_BOOT));
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_BOOT), 0);
  esp_sleep_enable_timer_wakeup(kOffCheckUs);
  gpio_deep_sleep_hold_en();
  esp_deep_sleep_start();
  for (;;) {}
}

// Attend les écritures et la radio, puis bloque tout nouvel accès au bus.
static void settle() {
  meshFlush();
  const uint32_t start = millis();
  while ((holds > 0 || meshIdleMs() == 0) && millis() - start < kOffWaitMs) delay(20);
  meshFlush();  // les accusés arrivés pendant l'attente ; avant le verrou SPI, que la tâche mesh peut attendre
  log_i("arrêt, %d tâche(s) encore active(s)", holds.load());
  report();
  // Jamais relâché : plus aucune tâche ne peut commencer une écriture.
  static spi_bus::Lock *forever = new spi_bus::Lock;
  (void)forever;
  SD.end();
}

void restart() {
  settle();
  ESP.restart();
}

void off() {
  settle();
  ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);

  delay(500);  // la dalle finit de décharger ses tensions
  if (!vbusPresent()) cutBattery();
  // Encore alimentée : USB branché, ou coupure refusée.
  touch::sleep();
  spi_bus::cutRail();
  gpio_hold_en(static_cast<gpio_num_t>(PIN_LORA_RST));
  while (digitalRead(PIN_BOOT) == LOW) delay(10);  // sinon réveil immédiat
  deepSleep();
}

void resumeOff() {
  if (offMark == kMagic && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER) {
    gpio_deep_sleep_hold_dis();  // libère le bus I2C ; radio et tactile gardent leur propre maintien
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

// --- Réglages et état -------------------------------------------------------

bool autoSleep() { return sleepWanted; }
void setAutoSleep(bool on) {
  sleepWanted = on;
  sleepCrashed = false;
  prefs.putBool("sleep", on);
}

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
  if (!sleepWanted) s.blocked = "coupée";
  else if (sleepCrashed) s.blocked = "coupée après un plantage";
  else if (usbPresent()) s.blocked = "en pause, USB branché";
  return s;
}

void begin() {
  prefs.begin("power");
  sleepWanted = prefs.getBool("sleep", true);
  offHours = prefs.getUChar("off_hours", 0);
  offChoice = constrain(prefs.getUChar("off_image", 0), 0, kOffImages - 1);

  const esp_reset_reason_t reason = esp_reset_reason();
  const bool crash = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
                     reason == ESP_RST_WDT || reason == ESP_RST_BROWNOUT;
  sleepCrashed = crash && sleepMark == kMagic;
  sleepMark = 0;
  if (sleepCrashed) log_e("redémarrage pendant une veille (raison %d) : veille coupée jusqu'au prochain démarrage", reason);
  else log_i("démarrage, raison %d", reason);

  pinMode(PIN_BOOT, INPUT_PULLUP);
  pinMode(PIN_EXPANDER_INT, INPUT_PULLUP);
  // La PSRAM est sur la même alimentation que la flash : la couper effacerait l'écran et les apps.
  esp_sleep_pd_config(ESP_PD_DOMAIN_VDDSDIO, ESP_PD_OPTION_ON);
  // La dalle est pilotée ligne à ligne par le processeur : pleine vitesse pendant le rendu.
  if (lv_disp_t *disp = lv_disp_get_default())
    disp->driver->render_start_cb = [](lv_disp_drv_t *) { setCpuFrequencyMhz(240); };
  limitInput();
  if (hal::radioWanted()) gps::sleepAsync();
}

}  // namespace power
