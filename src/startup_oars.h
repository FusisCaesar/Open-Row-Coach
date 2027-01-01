#pragma once

#include <M5Unified.h>
#include "palette.h"

namespace oarsetup {
// Crew supplies an editor for a zero-based seat, or -1 for all seats.
using OpenSeat = void (*)(int);
void begin(bool automatic, OpenSeat editor = nullptr);
void chooseBoat();  // open the boat picker from Crew
bool choosingBoat();
bool showingOverview();
bool back();  // true when a nested setup page consumed Back
bool leave();
bool update(bool pressed);  // true when startup should continue
bool tap(int x, int y);     // coordinates inside the content canvas
void draw(M5Canvas& canvas, const Palette& colors);
}  // namespace oarsetup
