#pragma once

#include <M5Unified.h>

#include "i18n.h"
#include "navigation.h"
#include "palette.h"
#include "press_feedback.h"

// The tiles of the pull-down overview: one tile for each screen of the current mode plus
// Settings, in at most two rows. ui.cpp owns the quick settings below them and the taps.
namespace overview {

constexpr int WIDTH = 1280;
constexpr int GAP = 16;
constexpr int TILE_H = 140;

inline const char* screenName(navigation::Screen sc) {
    using navigation::Screen;
    switch (sc) {
        case Screen::Home: return i18n::pick("HOME", "HOOFDSCHERM");
        case Screen::Map: return i18n::pick("MAP", "KAART");
        case Screen::Efficiency: return i18n::tr(i18n::EffTitle);
        case Screen::Stroke: return i18n::tr(i18n::StrokeTitle);
        case Screen::Crew: return i18n::tr(i18n::CrewTitle);
        case Screen::Plot: return i18n::pick("PLOT", "GRAFIEK");
        case Screen::Settings: return i18n::pick("SETTINGS", "INSTELLINGEN");
        case Screen::Sessions: return i18n::pick("SESSIONS", "SESSIES");
        case Screen::Training: return i18n::pick("TRAINING", "TRAINING");
        default: return "";
    }
}

inline void tileRect(int k, int count, int& x, int& y, int& width) {
    int columns = navigation::menuColumns(count);
    width = (WIDTH - (columns + 1) * GAP) / columns;
    x = GAP + (k % columns) * (width + GAP);
    y = GAP + (k / columns) * (TILE_H + GAP);
}

inline void drawTiles(M5Canvas& c, const Palette& p, const navigation::Screen* tiles, int n,
                      navigation::Screen current) {
    c.setTextSize(1);
    for (int k = 0; k < n; k++) {
        int x, y, width;
        tileRect(k, n, x, y, width);
        bool cur = tiles[k] == current;
        c.fillRoundRect(x, y, width, TILE_H, 18, cur ? p.accent : p.btn);
        c.drawRoundRect(x, y, width, TILE_H, 18, p.dim);
        const char* name = screenName(tiles[k]);
        c.setFont(&fonts::FreeSansBold24pt7b);
        if (c.textWidth(name) > width - 24) c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(cur ? p.bg : p.btnText);
        c.setTextDatum(middle_center);
        c.drawString(name, x + width / 2, y + TILE_H / 2);
        press::outline(c, x, y, width, TILE_H, 18);
    }
}

}  // namespace overview
