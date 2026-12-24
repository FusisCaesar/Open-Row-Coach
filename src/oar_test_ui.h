#pragma once

#include <M5Unified.h>
#include "palette.h"

namespace oartestui {
void open(int seat, bool sculling);
bool visible();
void close();
bool back();
void tap(int x, int y);
void update();
void draw(M5Canvas& canvas, const Palette& palette);
}
