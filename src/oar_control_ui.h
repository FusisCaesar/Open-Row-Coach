#pragma once

#include <M5Unified.h>

#include "oars.h"
#include "palette.h"

namespace oarcontrolui {
void open(int seat, oars::Side side, uint16_t id, bool linkNow = false);
bool visible();
bool locked();  // keep approval, confirmation and transfer screens in the foreground
bool canBack();
void back();
void close();
void tap(int x, int y, const oars::View& sensors);
void draw(M5Canvas& canvas, const Palette& palette, const oars::View& sensors, bool compactTitle = false);
}  // namespace oarcontrolui
