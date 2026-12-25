#include "hal/display.h"

int pageTurns = 0;

namespace display {
bool begin() { return true; }
void requestQuality() {}
void requestClean() {}
void requestPageTurn() { pageTurns++; }
void setVcom(int) {}
}  // namespace display
