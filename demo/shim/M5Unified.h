#pragma once

// Host stand-in for M5Unified. The screens draw with the real M5GFX software renderer into one
// 1280x720 RGB565 canvas; the page reads that canvas out and feeds touch back in.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <M5GFX.h>
#include <utility/Touch_Class.hpp>

#include "Arduino.h"

using namespace lgfx::v1::textdatum;

#define TFT_BLACK 0x0000
#define TFT_WHITE 0xFFFF
#define TFT_RED 0xF800
#define TFT_GREEN 0x07E0
#define TFT_YELLOW 0xFFE0
#define TFT_ORANGE 0xFDA0

namespace m5 {
using touch_detail_t = Touch_Class::touch_detail_t;
}

// The tablet's panel is portrait and rotated in hardware; the canvas here is already landscape, so
// rotation and backlight requests change nothing.
class DemoDisplay : public M5Canvas {
public:
    void setRotation(uint_fast8_t) {}
    uint_fast8_t getRotation() const { return 3; }
    void setBrightness(uint8_t) {}
};

class DemoTouch : public m5::Touch_Class {
public:
    // Called once per UI step with the pointer state from the page.
    void feed(uint32_t ms, bool down, int x, int y);
};

struct DemoPower {
    void setExtOutput(bool) {}
    int getBatteryVoltage() { return 7900; }
    void powerOff() { demo::requestRestart(); }
};

struct DemoImu {
    bool update() { return false; }
    void getAccel(float* x, float* y, float* z) { *x = *y = *z = 0; }
    void getGyro(float* x, float* y, float* z) { *x = *y = *z = 0; }
};

struct M5Object {
    DemoDisplay Display;
    DemoTouch Touch;
    DemoPower Power;
    DemoImu Imu;
};
extern M5Object M5;
