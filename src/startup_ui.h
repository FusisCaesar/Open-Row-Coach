#pragma once

#include <M5Unified.h>

#include "palette.h"

// Uses the existing Settings canvas and Wi-Fi picker. Coordinates are local
// to the canvas, which sits just below the normal top bar.
namespace startup {

void splash(M5Canvas& canvas, const Palette& colors);
bool active();
bool homeRequested();
bool wifi();
void update(bool pressed);
void draw(bool feedbackChanged);
m5::touch_detail_t readTouch();
bool pressNavigation(int x, int y);
void tap(int x, int y);
void dismiss();
bool scrollable();
void dragStart(int x, int y);
void dragMove(int x, int y);
void dragEnd(int x, int y);

}  // namespace startup
