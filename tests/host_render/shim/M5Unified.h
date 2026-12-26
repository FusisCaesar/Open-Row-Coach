#pragma once

// Host stand-in for M5Unified: the real M5GFX/LovyanGFX software renderer draws into sprites in
// memory, so the screens' own drawing code runs unchanged without a display or a device.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <M5GFX.h>

using namespace lgfx::v1::textdatum;

#define TFT_BLACK 0x0000
#define TFT_WHITE 0xFFFF
#define TFT_RED 0xF800
#define TFT_GREEN 0x07E0
#define TFT_YELLOW 0xFFE0
#define TFT_ORANGE 0xFDA0

struct M5Object {
    M5Canvas Display;
};
extern M5Object M5;

uint32_t millis();
