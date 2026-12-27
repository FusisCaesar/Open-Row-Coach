#pragma once

#include <M5Unified.h>

#include "palette.h"

// Full content screen for the changes in a firmware release.
// Coordinates are local to the canvas below the top bar.
namespace ota_notes_ui {

enum class Action : uint8_t { None, Install, Dismiss };

void offer();          // show the notes for the update that is available
void showInstalled();  // show this firmware's notes once after an update
bool visible();
void draw(M5Canvas& canvas, const Palette& pal);
Action tap(int x, int y);

}  // namespace ota_notes_ui
