#pragma once

// Shows the power-off image full screen: /poweroff.bmp from the SD card if it is
// suitable (540x960, 24-bit, uncompressed), otherwise the one chosen in the settings.
// `note`: short text added at the bottom, or nullptr.
void showOffScreen(const char *note);
