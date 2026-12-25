#pragma once

namespace touch {

// Detects the controller fitted on this batch (GT911) and connects it to LVGL.
// Returns its name, or nullptr if none answers.
const char *begin();
bool homePressed();
// Before a deep sleep or a power cut. Only a restart wakes the controller.
void sleep();

// Touch panel asleep while the device stays on: 3 mA less. False if this panel cannot do it.
bool doze();
void wake();
bool asleep();

}  // namespace touch
