// Vector icons for buttons, drawn with M5GFX primitives so they scale to any size.
#pragma once

#include <M5GFX.h>

namespace icons {

enum class Icon {
    Pencil, Trash, Download, Upload, Refresh, Check, Plus, Minus, Sun, Moon, Compass, BoatBow, BoatHead, Locate,
    Copy, Route, Home, MapPin, Gauge, StrokeCurve, Crew, Chart, List, Stopwatch, Gear, Heart, Fob, Power,
    Bluetooth, Wifi
};

// Draws `icon` centred on (cx, cy) inside a box of size x size; `bg` is the colour behind it
// (used for cut-outs).
void draw(M5Canvas& c, Icon icon, int cx, int cy, int size, uint16_t color, uint16_t bg);

// Battery with a proportional fill. A negative level leaves the outline empty.
void drawBattery(M5Canvas& c, int cx, int cy, int width, int level, uint16_t color, uint16_t bg);

// On/off switch: a pill with a knob, lit in `on` colour when set.
void drawSwitch(M5Canvas& c, int x, int y, int w, int h, bool set, uint16_t on, uint16_t off, uint16_t knob);

}  // namespace icons
