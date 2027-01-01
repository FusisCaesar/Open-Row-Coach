#pragma once

#include <M5Unified.h>

#include "oars.h"
#include "palette.h"

namespace oarcontrolui {
// Share the automatic status read between seat details and its Manage button.
void beginSeat();
void refreshSeat(const oars::SensorView& sensor, oars::Side side);
void open(int seat, oars::Side side, uint16_t id, bool linkNow = false);
void openUpdates();  // Whole boat, without a selected seat.
bool visible();
bool locked();  // keep approval, confirmation and transfer screens in the foreground
bool canBack();
void back();
void close();
void tap(int x, int y, const oars::View& sensors);
void draw(M5Canvas& canvas, const Palette& palette, const oars::View& sensors, bool compactTitle = false);
}  // namespace oarcontrolui
