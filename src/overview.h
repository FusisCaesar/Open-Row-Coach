#pragma once

#include <M5Unified.h>

#include "i18n.h"
#include "icons.h"
#include "navigation.h"
#include "palette.h"
#include "press_feedback.h"

// The pull-down overview: one tile for each screen of the current mode plus Settings, in at most
// two rows, and the quick settings below them. Each tile and cell is an icon with at most a word or
// two; ui.cpp owns the taps and the state.
namespace overview {

constexpr int WIDTH = 1280;
constexpr int GAP = 16;
constexpr int TILE_H = 140;

inline const char* screenName(navigation::Screen sc) {
    using navigation::Screen;
    switch (sc) {
        case Screen::Home: return i18n::pick("HOME", "HOME");
        case Screen::Map: return i18n::pick("MAP", "KAART");
        case Screen::Connection: return i18n::pick("EXPERIMENTAL", "EXPERIMENTEEL");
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

inline icons::Icon screenIcon(navigation::Screen sc) {
    using navigation::Screen;
    switch (sc) {
        case Screen::Home: return icons::Icon::Home;
        case Screen::Map: return icons::Icon::MapPin;
        case Screen::Connection: return icons::Icon::Gauge;
        case Screen::Crew: return icons::Icon::Crew;
        case Screen::Plot: return icons::Icon::Chart;
        case Screen::Settings: return icons::Icon::Gear;
        case Screen::Sessions: return icons::Icon::List;
        case Screen::Training: return icons::Icon::Stopwatch;
        default: return icons::Icon::Home;
    }
}

// Single-line tiles share a font. The experimental tile has a smaller two-line label.
inline const lgfx::IFont* labelFont(M5Canvas& c, const navigation::Screen* tiles, int n) {
    int x, y, width;
    tileRect(0, n, x, y, width);
    c.setFont(&fonts::FreeSansBold18pt7b);
    for (int k = 0; k < n; k++)
        if (tiles[k] != navigation::Screen::Connection && c.textWidth(screenName(tiles[k])) > width - 20)
            return &fonts::FreeSansBold12pt7b;
    return &fonts::FreeSansBold18pt7b;
}

inline void drawTiles(M5Canvas& c, const Palette& p, const navigation::Screen* tiles, int n,
                      navigation::Screen current) {
    c.setTextSize(1);
    const lgfx::IFont* font = labelFont(c, tiles, n);
    for (int k = 0; k < n; k++) {
        int x, y, width;
        tileRect(k, n, x, y, width);
        bool cur = tiles[k] == current;
        uint16_t fill = cur ? p.accent : p.btn;
        uint16_t ink = cur ? p.bg : p.btnText;
        c.fillRoundRect(x, y, width, TILE_H, 18, fill);
        c.drawRoundRect(x, y, width, TILE_H, 18, p.dim);
        bool experiment = tiles[k] == navigation::Screen::Connection;
        icons::draw(c, screenIcon(tiles[k]), x + width / 2, y + (experiment ? 38 : 52),
                    experiment ? 50 : 68, ink, fill);
        c.setFont(experiment ? &fonts::FreeSansBold12pt7b : font);
        c.setTextColor(ink);
        c.setTextDatum(middle_center);
        c.drawString(screenName(tiles[k]), x + width / 2, y + TILE_H - (experiment ? 53 : 26));
        if (experiment) {
            c.setFont(&fonts::FreeSansBold9pt7b);
            c.drawString(i18n::pick("Catch & Connection", "Inpik & verbinding"), x + width / 2, y + TILE_H - 20);
        }
        press::outline(c, x, y, width, TILE_H, 18);
    }
}

// ---- quick settings ---------------------------------------------------------------------

constexpr int Q_GAP = GAP;
constexpr int Q_W = (WIDTH - 4 * Q_GAP) / 3;
constexpr int Q_H = 100;
constexpr int Q_Y = 2 * GAP + 2 * TILE_H + GAP + 8;
constexpr int STEP_W = 110;  // the - and + areas of the brightness cell

enum Cell { CellTheme, CellBright, CellHr, CellRemote, CellRestart, CellPower, CELLS };

inline void cellRect(int j, int& x, int& y) {
    x = Q_GAP + (j % 3) * (Q_W + Q_GAP);
    y = Q_Y + (j / 3) * (Q_H + Q_GAP);
}

struct Quick {
    bool day;
    int brightnessPct;
    bool hrPairing, hrSaved, remotePairing, remoteSaved;
    const char* hrName;
    const char* remoteName;
    bool restartArmed, powerArmed;
};

// One cell: an icon, a word for the action and, when there is one, a small line under it.
inline void drawCell(M5Canvas& c, const Palette& p, int j, icons::Icon icon, const char* word, const char* sub,
                     uint16_t fill, uint16_t ink, uint16_t iconInk) {
    int x, y;
    cellRect(j, x, y);
    c.fillRoundRect(x, y, Q_W, Q_H, 18, fill);
    c.drawRoundRect(x, y, Q_W, Q_H, 18, p.dim);
    icons::draw(c, icon, x + 52, y + Q_H / 2, 52, iconInk, fill);
    c.setClipRect(x + 96, y, Q_W - 108, Q_H);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(ink);
    c.setTextDatum(middle_left);
    c.drawString(word, x + 96, sub && sub[0] ? y + 36 : y + Q_H / 2);
    if (sub && sub[0]) {
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(p.label);
        c.drawString(sub, x + 96, y + 72);
    }
    c.clearClipRect();
    press::outline(c, x, y, Q_W, Q_H, 18);
}

inline void drawQuick(M5Canvas& c, const Palette& p, const Quick& q) {
    c.setTextSize(1);
    drawCell(c, p, CellTheme, q.day ? icons::Icon::Sun : icons::Icon::Moon, q.day ? i18n::pick("LIGHT", "LICHT") : i18n::pick("DARK", "DONKER"),
             nullptr, p.btn, p.btnText, p.btnText);

    {  // brightness: - sun value +
        int x, y;
        cellRect(CellBright, x, y);
        c.fillRoundRect(x, y, Q_W, Q_H, 18, p.btn);
        c.drawRoundRect(x, y, Q_W, Q_H, 18, p.dim);
        char pct[8];
        snprintf(pct, sizeof(pct), "%d%%", q.brightnessPct);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(p.btnText);
        c.setTextDatum(middle_center);
        int cx = x + Q_W / 2;
        icons::draw(c, icons::Icon::Sun, cx - 52, y + Q_H / 2, 44, p.btnText, p.btn);
        c.drawString(pct, cx + 24, y + Q_H / 2);
        for (int side = 0; side < 2; side++) {
            int bx = side == 0 ? x + 10 : x + Q_W - 10 - (STEP_W - 20);
            c.fillRoundRect(bx, y + 10, STEP_W - 20, Q_H - 20, 14, p.bg);
            c.drawRoundRect(bx, y + 10, STEP_W - 20, Q_H - 20, 14, p.dim);
            icons::draw(c, side == 0 ? icons::Icon::Minus : icons::Icon::Plus, bx + (STEP_W - 20) / 2, y + Q_H / 2, 40,
                        p.btnText, p.bg);
            press::outline(c, bx, y + 10, STEP_W - 20, Q_H - 20, 14);
        }
    }

    drawCell(c, p, CellHr, icons::Icon::Heart, q.hrPairing ? "..." : q.hrSaved ? i18n::pick("FORGET", "VERGEET") : i18n::pick("PAIR", "KOPPEL"),
             q.hrSaved && !q.hrPairing ? q.hrName : nullptr, p.btn, p.btnText, q.hrSaved ? p.ok : p.btnText);
    drawCell(c, p, CellRemote, icons::Icon::Fob, q.remotePairing ? "..." : q.remoteSaved ? i18n::pick("FORGET", "VERGEET") : i18n::pick("PAIR", "KOPPEL"),
             q.remoteSaved && !q.remotePairing ? q.remoteName : nullptr, p.btn, p.btnText, q.remoteSaved ? p.ok : p.btnText);
    drawCell(c, p, CellRestart, icons::Icon::Refresh, q.restartArmed ? i18n::pick("CONFIRM", "BEVESTIG") : i18n::pick("RESTART", "HERSTART"),
             nullptr, q.restartArmed ? p.warn : p.btn, q.restartArmed ? p.bg : p.btnText, q.restartArmed ? p.bg : p.btnText);
    drawCell(c, p, CellPower, icons::Icon::Power, q.powerArmed ? i18n::pick("CONFIRM", "BEVESTIG") : i18n::pick("OFF", "UIT"),
             nullptr, q.powerArmed ? p.warn : p.btn, q.powerArmed ? p.bg : p.btnText, q.powerArmed ? p.bg : p.btnText);
}

}  // namespace overview
