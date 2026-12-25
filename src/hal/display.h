#pragma once
// E-ink panel. No Arduino type: the simulator provides a fake version (sim/display_sim.cpp).

namespace display {

bool begin();
// Next refresh: careful transition (screen change).
void requestQuality();
// Next refresh: full clean of the panel.
void requestClean();
// Next refresh: book page turned. Fast, flash-free transition, with a careful pass every few
// pages instead of the full clean used by the other screens.
void requestPageTurn();
void setVcom(int millivolts);

}  // namespace display
