#pragma once

#include <M5Unified.h>

#include "palette.h"

// On-screen keyboard with a text field, for naming maps and recordings. Draws into
// the caller's canvas from `top` down, across the canvas width.
namespace osk {

enum class Result : uint8_t { None, Save, Cancel };

// Name: first letter capital, for map and session titles.
// Secret: masked Wi-Fi password with a show/hide button. Plain: URL.
// Email: dedicated @ key. Code: digits only, with a large keypad.
enum class Kind : uint8_t { Name, Secret, Plain, Email, Code };

void start(const char* current, int maxLen, Kind kind = Kind::Name);
const char* text();  // names have trailing spaces trimmed on SAVE

void draw(M5Canvas& cv, int top, const Palette& c, const char* action = nullptr);
Result tap(int x, int y, int width, int top);

}  // namespace osk
