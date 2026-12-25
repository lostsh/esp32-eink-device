#include "touch.h"

#include <Arduino.h>
#include <TouchDrvGT911.hpp>
#include <Wire.h>
#include <lvgl.h>

#include "pins.h"

namespace touch {

static TouchDrvGT911 gt911;
static bool homeFlag = false;
static bool dozing = false;

static bool readGt911(lv_point_t *p) {
  // The controller publishes at roughly the rate it is read: a missing point is only
  // a release if it lasts.
  static constexpr uint32_t kReleaseMs = 60;
  static uint32_t seenAt = 0;
  static bool pressed = false;
  int16_t x, y;
  if (gt911.isPressed() && gt911.getPoint(&x, &y, 1)) {
    p->x = x;
    p->y = y;
    seenAt = millis();
    pressed = true;
  } else if (pressed && millis() - seenAt > kReleaseMs) {
    pressed = false;
  }
  return pressed;
}

static bool (*readPoint)(lv_point_t *) = nullptr;

static void readCb(lv_indev_drv_t *, lv_indev_data_t *data) {
  static lv_point_t last;
  data->state = !dozing && readPoint(&last) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point = last;
}

// Also resets the chip, on every call.
static bool beginGt911() { return gt911.begin(Wire, GT911_SLAVE_ADDRESS_L, PIN_I2C_SDA, PIN_I2C_SCL); }

const char *begin() {
  const char *name = nullptr;
  gt911.setPins(PIN_TOUCH_RST, PIN_TOUCH_INT);
  if (beginGt911()) {
    gt911.setInterruptMode(LOW_LEVEL_QUERY);
    gt911.setHomeButtonCallback([](void *) { homeFlag = true; }, nullptr);
    readPoint = readGt911;
    name = "GT911";
  }
  if (!name) return nullptr;

  static lv_indev_drv_t drv;
  lv_indev_drv_init(&drv);
  drv.type = LV_INDEV_TYPE_POINTER;
  drv.read_cb = readCb;
  lv_indev_drv_register(&drv);
  return name;
}

bool homePressed() {
  const bool pressed = homeFlag;
  homeFlag = false;
  return pressed;
}

bool doze() {
  if (dozing || readPoint != readGt911) return dozing;
  gt911.sleep();  // leaves the interrupt pin low, which the chip requires
  return dozing = true;
}

// The chip's own wake-up (a pulse on the interrupt pin) can leave it answering on I2C but blind to
// touches: do the same hardware reset as at boot instead, about 50 ms.
void wake() {
  if (!dozing) return;
  bool ready = false;
  for (int i = 0; i < 3 && !ready; i++) ready = beginGt911() && gt911.setInterruptMode(LOW_LEVEL_QUERY);
  if (!ready) log_e("touch: no answer after the wake-up");
  dozing = homeFlag = false;
}

bool asleep() { return dozing; }

void sleep() {
  if (readPoint == readGt911) gt911.sleep();
  // Held in reset during deep sleep, as the factory firmware does.
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  gpio_hold_en(static_cast<gpio_num_t>(PIN_TOUCH_RST));
}

}  // namespace touch
