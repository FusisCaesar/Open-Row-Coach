#include "ui.h"

#include <M5Unified.h>

#include <atomic>
#include <cstring>
#include <esp_heap_caps.h>

#include "board.h"
#include "button_face.h"
#include "camera.h"
#include "cloud.h"
#include "display_fb.h"
#include "config.h"
#include "efficiency.h"
#include "gps_nav.h"
#include "hr.h"
#include "icons.h"
#include "keyboard.h"
#include "imu_stroke.h"
#include "i18n.h"
#include "logger.h"
#include "map_data.h"
#include "map_job.h"
#include "map_view.h"
#include "maps_ui.h"
#include "navigation.h"
#include "net.h"
#include "oars.h"
#include "overview.h"
#include "oar_control.h"
#include "oar_control_ui.h"
#include "crew_live.h"
#include "oar_setup.h"
#include "oar_test_ui.h"
#include "ota.h"
#include "ota_notes_ui.h"
#include "press_feedback.h"
#include "remote.h"
#include "metrics.h"
#include "race_start.h"
#include "rtclock.h"
#include "segments.h"
#include "sessions_ui.h"
#include "settings.h"
#include "startup_oars.h"
#include "startup_ui.h"
#include "stroke_anatomy.h"
#include "sysinfo.h"
#include "tap_confirm.h"
#include "target_eta.h"
#include "targets.h"
#include "track.h"
#include "training_history.h"
#include "training_session.h"
#include "training_ui.h"

namespace ui {

namespace {

// ---- layout (landscape 1280 x 720) ---------------------------------------
constexpr int W = 1280;
constexpr int H = 720;
constexpr int BAR_H = 56;
constexpr int CLOCK_X = 16, CLOCK_W = 112;
constexpr int STATUS_W = 74, STATUS_COUNT = 6, STATUS_X = W - STATUS_COUNT * STATUS_W;
constexpr int BAR_LEFT_END = 360;
constexpr int BAR_MID_X = BAR_LEFT_END, BAR_MID_END = STATUS_X - 8;
constexpr int BIG_W = 640, BIG_H = 232;
constexpr int SMALL_Y = BAR_H + 2 * BIG_H;
constexpr int SMALL_W = 320, SMALL_H = 100;
constexpr int BTN_Y = SMALL_Y + SMALL_H;
constexpr int BTN_COUNT = 5;
constexpr int BTN_W = W / BTN_COUNT, BTN_H = H - BTN_Y;
// Camera picture-in-picture: left half, metrics stacked on the right.
constexpr int PIP_W = 640, PIP_H = 360;
constexpr int PIP_INFO_Y = BAR_H + PIP_H + 4;
// Camera full screen: one row of small metric tiles above the image.
constexpr int FULL_CAM_Y = BAR_H + SMALL_H;
constexpr int FULL_CAM_H = BTN_Y - FULL_CAM_Y;
constexpr int CONTENT_H = BTN_Y - BAR_H;
constexpr int PLOT_H = 430;
constexpr int ROW_H = 67;
constexpr int PLOT_POINTS = 600;   // 6 s at 100 Hz
constexpr float PLOT_RANGE_G = 0.6f;

using navigation::Screen;
enum PipMode : uint8_t { PipOff = 0, PipCamera = 1, PipMap = 2 };
// Efficiency screen: chart on the left, score and technique on the right, coaching hint below.
constexpr int EFF_H = BTN_Y - ROW_H - BAR_H;
constexpr int EFF_CHART_W = 800, EFF_PANEL_W = W - EFF_CHART_W;

struct Theme {
    uint16_t bg, fg, label, accent, dim, btn, btnText, warn, ok, caution;
};
const Theme NIGHT = {TFT_BLACK, TFT_WHITE, 0xAD55, TFT_YELLOW, 0x39E7, 0x2124, TFT_WHITE, TFT_RED, TFT_GREEN, TFT_ORANGE};
const Theme DAY = {TFT_WHITE, TFT_BLACK, 0x31A6, 0x001F, 0xC618, 0xDEFB, TFT_BLACK, 0xC000, 0x0400, 0xCB20};

M5Canvas bigC(&M5.Display);
M5Canvas smallC(&M5.Display);
M5Canvas barC(&M5.Display);
M5Canvas rowC(&M5.Display);
M5Canvas plotC(&M5.Display);
M5Canvas btnC(&M5.Display);
M5Canvas setC(&M5.Display);
M5Canvas setTabC(&M5.Display);
M5Canvas wifiC(&M5.Display);
M5Canvas mapC(&M5.Display);     // full-size map area (Map screen or full-on-Main)
M5Canvas mapPipC(&M5.Display);  // picture-in-picture map
M5Canvas effC(&M5.Display);     // efficiency chart
M5Canvas effP(&M5.Display);     // efficiency score and technique panel

bool crewAvailable();
void cancelOarPairing();
void enterSeatSetup();
void openSegments();
void openCrewBoats();
void openCrewSensors();

Screen screen = Screen::Home;
Screen oarBack = Screen::Settings;
Screen gpsBack = Screen::Home;
Screen tgtBack = Screen::Home;
Screen segBack = Screen::Home;
Screen settingsBack = Screen::Home;
const Theme* th = &NIGHT;
bool forceRedraw = true;
camera::Status camShown = camera::Status::Off;
uint32_t lastMap = 0;
uint32_t lastMapScan = 0;
bool dragging = false;
// On-map edit / place controls, top-left of the full map.
constexpr int MAPS_BTN_X = 16, MAPS_BTN_Y = 16, MAPS_BTN_W = 170, MAPS_BTN_H = 64;

struct Cache {
    char text[120];
};
Cache tileCache[TILE_SLOTS], btnCache[BTN_COUNT], rowCache[14];
TapConfirm pending;

char hint[48] = "";
uint32_t hintUntil = 0;

// A piece started by the start line. The finish line stops it and opens the result.
struct RaceResult {
    bool open = false;
    int segment = -1;
    bool live = false;
    char name[48] = "";
    char saved[16] = "";
    float course = 0;
    float elapsed = 0;
    float distance = 0;
    float avgSplit = 0;
    float avgRate = 0;
    int strokes = 0;
    float avgHr = 0;
    int maxHr = 0;
} race;
RaceStart raceStart;
TargetEta targetEta;
float offerMetres = 0;
bool raceTiles() { return raceStart.armed >= 0 || race.live; }

// The pull-down overview (swipe down from the top bar): screens and a few quick settings on top of the screen.
bool menuOpen = false;
bool modalOpen() { return race.open || menuOpen || ota_notes_ui::visible(); }
uint32_t lastFrame = 0;
uint32_t lastPlot = 0;
uint32_t lastEff = 0, effVersion = 0;
uint32_t lastStroke = 0, strokeVersion = 0;
uint32_t lastBattery = 0;

imu::PlotPoint plotBuf[PLOT_POINTS];

// ---- formatting ------------------------------------------------------------

void fmtSplit(char* out, size_t n, float s) {
    if (s <= 0 || s >= 600) {
        snprintf(out, n, "-:--.-");
        return;
    }
    int tenths = (int)lroundf(s * 10);
    snprintf(out, n, "%d:%02d.%d", tenths / 600, (tenths / 10) % 60, tenths % 10);
}

void fmtTime(char* out, size_t n, float s) {
    if (s < 3600) {
        int tenths = (int)(s * 10);
        snprintf(out, n, "%d:%02d.%d", tenths / 600, (tenths / 10) % 60, tenths % 10);
    } else {
        int sec = (int)s;
        snprintf(out, n, "%d:%02d:%02d", sec / 3600, (sec / 60) % 60, sec % 60);
    }
}

uint16_t adviceColor(const efficiency::RatioCheck& rc) {
    switch (rc.advice) {
        case efficiency::Advice::None: return th->fg;
        case efficiency::Advice::Good: return th->ok;
        default: return rc.far ? th->warn : th->caution;
    }
}

// Green near the rower's usual value, orange above it, red well above it (lower is better).
uint16_t usualColor(float value, float usual) {
    if (usual <= 0 || value <= 0) return th->fg;
    return value <= 1.1f * usual ? th->ok : value <= 1.25f * usual ? th->caution : th->warn;
}

uint16_t scoreColor(int score) {
    return score <= 0 ? th->fg : score >= 93 ? th->ok : score >= 85 ? th->caution : th->warn;
}

bool changed(Cache& c, const char* text) {
    if (!forceRedraw && strcmp(c.text, text) == 0) return false;
    strlcpy(c.text, text, sizeof(c.text));
    return true;
}

void showHint(const char* text) {
    strlcpy(hint, text, sizeof(hint));
    hintUntil = millis() + 2500;
}

// ---- drawing primitives ----------------------------------------------------

void drawValue(M5Canvas& c, const char* value, int top, float maxScale, uint16_t color) {
    c.setFont(&fonts::Font7);
    c.setTextSize(1);
    int tw = c.textWidth(value);
    int fh = c.fontHeight();
    float s = maxScale;
    if (tw > 0) s = fminf(s, (c.width() - 40) / (float)tw);
    s = fminf(s, (c.height() - top - 10) / (float)fh);
    c.setTextSize(s);
    c.setTextColor(color);
    c.setTextDatum(middle_center);
    c.drawString(value, c.width() / 2, top + (c.height() - top) / 2);
}

void drawTile(M5Canvas& c, int x, int y, const char* label, const char* unit, const char* value,
              bool big, uint16_t color, int unitColor = -1);

void fillMetric(TileMetric m, const metrics::View& v, char* label, char* unit, char* value, size_t vn,
                uint16_t& color, int& unitColor) {
    color = th->fg;
    unitColor = -1;
    label[0] = unit[0] = value[0] = '\0';
    switch (m) {
        case TileMetric::Split:
            strcpy(label, "SPLIT");
            strcpy(unit, "/500m");
            fmtSplit(value, vn, v.split);
            break;
        case TileMetric::Rate:
            strcpy(label, i18n::pick("RATE", "TEMPO"));
            strcpy(unit, "spm");
            color = th->accent;
            if (v.rate > 0) snprintf(value, vn, "%d", (int)lroundf(v.rate));
            else snprintf(value, vn, "--");
            break;
        case TileMetric::Distance:
            strcpy(label, i18n::pick("DISTANCE", "AFSTAND"));
            strcpy(unit, "m");
            snprintf(value, vn, "%d", (int)v.distance);
            break;
        case TileMetric::Time:
            strcpy(label, i18n::pick("TIME", "TIJD"));
            fmtTime(value, vn, v.elapsed);
            break;
        case TileMetric::DistStroke:
            strcpy(label, i18n::pick("DIST/STROKE", "M / SLAG"));
            strcpy(unit, v.dpsFused ? "m*" : "m");
            if (v.dps > 0) snprintf(value, vn, "%.1f", v.dps);
            else snprintf(value, vn, "--");
            break;
        case TileMetric::AvgSplit:
            strcpy(label, i18n::pick("AVG SPLIT", "GEM SPLIT"));
            strcpy(unit, "/500m");
            fmtSplit(value, vn, v.avgSplit);
            break;
        case TileMetric::AvgRate:
            strcpy(label, i18n::pick("AVG RATE", "GEM TEMPO"));
            strcpy(unit, "spm");
            if (v.avgRate > 0) snprintf(value, vn, "%.1f", v.avgRate);
            else snprintf(value, vn, "--");
            break;
        case TileMetric::Strokes:
            strcpy(label, i18n::pick("STROKES", "SLAGEN"));
            snprintf(value, vn, "%d", v.strokes);
            break;
        case TileMetric::HeartRate:
            strcpy(label, i18n::pick("HEART RATE", "HARTSLAG"));
            strcpy(unit, "bpm");
            if (v.hr > 0) snprintf(value, vn, "%d", v.hr);
            else snprintf(value, vn, "--");
            color = v.hr > 0 ? th->fg : th->warn;
            break;
        case TileMetric::AvgHr:
            strcpy(label, i18n::pick("AVG HR", "GEM HS"));
            strcpy(unit, "bpm");
            if (v.avgHr > 0) snprintf(value, vn, "%.0f", v.avgHr);
            else snprintf(value, vn, "--");
            color = v.avgHr > 0 ? th->fg : th->warn;
            break;
        case TileMetric::RecDrive: {
            strcpy(label, i18n::tr(i18n::EffRecDrive));
            efficiency::RatioCheck rc = efficiency::checkRatio(v.ratio, v.rate);
            strlcpy(unit, efficiency::adviceWord(rc.advice), 16);
            if (v.ratio > 0) snprintf(value, vn, "%.1f", v.ratio);
            else snprintf(value, vn, "--");
            color = adviceColor(rc);
            unitColor = (int)color;
            break;
        }
        case TileMetric::Speed:
            strcpy(label, i18n::pick("SPEED", "SNELHEID"));
            strcpy(unit, "m/s");
            if (v.speed > 0.05f) snprintf(value, vn, "%.1f", v.speed);
            else snprintf(value, vn, "--");
            break;
        case TileMetric::Dtt:
        case TileMetric::Ttt:
        case TileMetric::Finish: {
            // A selected segment counts down to its start line, then along the points to the finish.
            bool course = segments::selected() >= 0;
            bool toFinish = !course || race.live || (raceStart.armed < 0 && segments::onCourse());
            strcpy(label, m == TileMetric::Dtt ? (course ? (toFinish ? "DTF" : "DTS") : "DTT")
                               : m == TileMetric::Ttt ? (course ? (toFinish ? "TTF" : "TTS") : "TTT")
                                                       : (course && !toFinish ? "START" : "FINISH"));
            const char* name = course ? segments::selectedName() : targets::selectedName();
            if (name[0]) strlcpy(unit, name, 40);
            double blat = 0, blon = 0;
            gps::Snapshot g = gps::get();
            bool have = (g.lat != 0 || g.lon != 0) && (!raceTiles() || g.fix);
            if (have) {
                blat = g.lat;
                blon = g.lon;
            }
            float d = -1;
            if (have) {
                if (!course) d = targets::distanceFrom(blat, blon);
                else d = toFinish ? segments::remaining(blat, blon) : segments::distanceToStart(blat, blon);
            }
            if (m == TileMetric::Ttt) {
                int id = course ? segments::selected() : targets::selected();
                targetEta.update(course, toFinish, id, imu::live().strokes, d, v.split,
                                 v.state == metrics::State::Running, v.elapsed);
                if (targetEta.valid) {
                    fmtTime(value, vn, targetEta.etaS);
                    if (targetEta.finishS >= 0) {
                        char fin[24];
                        fmtTime(fin, sizeof(fin), targetEta.finishS);
                        snprintf(unit, 40, "FIN %s", fin);
                        unitColor = (int)th->accent;
                    }
                } else {
                    snprintf(value, vn, "--");
                }
            } else if (d < 0) {
                snprintf(value, vn, "--");
            } else if (m == TileMetric::Dtt) {
                snprintf(value, vn, "%d", (int)lroundf(d));
            } else if (v.avgSplit > 0) {
                fmtTime(value, vn, d * v.avgSplit / 500.0f);
            } else {
                snprintf(value, vn, "--");
            }
            break;
        }
        case TileMetric::Count:
        default:
            strcpy(label, "SPLIT");
            strcpy(unit, "/500m");
            fmtSplit(value, vn, v.split);
            break;
    }
}

void drawGraphSlot(int slot, int x, int y, bool big, TileMetric m, const metrics::View& v);

void drawSlot(int slot, int x, int y, bool big, const metrics::View& v) {
    TileMetric m = (TileMetric)settings::get().tiles[slot];
    // Keep the two usual pace cards; distance and time count down instead.
    static constexpr TileMetric raceLayout[] = {TileMetric::Split, TileMetric::Rate, TileMetric::Dtt, TileMetric::Ttt};
    if (raceTiles() && slot < 4) m = raceLayout[slot];
    if ((uint8_t)m >= (uint8_t)TileMetric::Count) m = TileMetric::Split;
    if (m == TileMetric::StrokeGraph || m == TileMetric::Oars) {
        drawGraphSlot(slot, x, y, big, m, v);
        return;
    }
    char label[16], unit[40], value[24];
    uint16_t color;
    int unitColor;
    fillMetric(m, v, label, unit, value, sizeof(value), color, unitColor);
    char key[120];
    snprintf(key, sizeof(key), "%d|%s|%s|%s|%u", (int)m, label, unit, value, (unsigned)color);
    if (!changed(tileCache[slot], key)) return;
    drawTile(big ? bigC : smallC, x, y, label, unit, value, big, color, unitColor);
}

void cycleTile(int slot, int dir) {
    if (slot < 0 || slot >= TILE_SLOTS || dir == 0) return;
    if (raceTiles() && slot < 4) return;
    int n = (int)TileMetric::Count;
    Settings& s = settings::get();
    s.tiles[slot] = (uint8_t)((s.tiles[slot] + dir + n) % n);
    settings::save();
    forceRedraw = true;
}

// Which of the eight slots is at (x, y), or -1. Same slot numbers in every layout.
// tileLeft / tileW are that slot's rectangle, so a tap can pick previous vs next.
int tileSlotAt(int x, int y, int* tileLeft = nullptr, int* tileW = nullptr) {
    auto hit = [&](int slot, int left, int width) {
        if (tileLeft) *tileLeft = left;
        if (tileW) *tileW = width;
        return slot;
    };
    if (y < BAR_H || y >= BTN_Y) return -1;
    const Settings& s = settings::get();
    bool topStrip = screen == Screen::Map || (screen == Screen::Home && s.pipMode != PipOff && s.camFull);
    if (topStrip) {
        if (y < BAR_H + SMALL_H) return hit(x / SMALL_W, (x / SMALL_W) * SMALL_W, SMALL_W);
        return -1;
    }
    if (screen != Screen::Home) return -1;
    if (s.pipMode != PipOff) {
        if (x < PIP_W && y >= BAR_H && y < BAR_H + PIP_H) return -1;
        if (x >= BIG_W && y >= BAR_H && y < BAR_H + BIG_H) return hit(0, BIG_W, BIG_W);
        if (x >= BIG_W && y >= BAR_H + BIG_H && y < BAR_H + 2 * BIG_H) return hit(1, BIG_W, BIG_W);
        if (y >= PIP_INFO_Y && y < PIP_INFO_Y + SMALL_H && x < PIP_W)
            return hit(2 + x / SMALL_W, (x / SMALL_W) * SMALL_W, SMALL_W);
        if (y >= SMALL_Y && y < SMALL_Y + SMALL_H)
            return hit(4 + x / SMALL_W, (x / SMALL_W) * SMALL_W, SMALL_W);
        return -1;
    }
    if (y < BAR_H + BIG_H) return hit(x / BIG_W, (x / BIG_W) * BIG_W, BIG_W);
    if (y < SMALL_Y) return hit(2 + x / BIG_W, (x / BIG_W) * BIG_W, BIG_W);
    if (y < SMALL_Y + SMALL_H) return hit(4 + x / SMALL_W, (x / SMALL_W) * SMALL_W, SMALL_W);
    return -1;
}

void drawTile(M5Canvas& c, int x, int y, const char* label, const char* unit, const char* value,
              bool big, uint16_t color, int unitColor) {
    c.fillSprite(th->bg);
    c.drawRoundRect(4, 4, c.width() - 8, c.height() - 8, 14, th->dim);
    c.setFont(big ? &fonts::FreeSansBold18pt7b : &fonts::FreeSansBold12pt7b);
    c.setTextSize(1);
    c.setTextColor(th->label);
    c.setTextDatum(top_left);
    c.drawString(label, 20, big ? 16 : 12);
    if (unitColor >= 0) c.setTextColor((uint16_t)unitColor);
    c.setTextDatum(top_right);
    // A target name can be longer than the corner, so it stops before the label.
    int unitMax = c.width() - 48 - c.textWidth(label);
    if (unit[0] && unitMax > 8) {
        c.setClipRect(c.width() - 20 - unitMax, 0, unitMax + 20, big ? 52 : 36);
        c.drawString(unit, c.width() - 20, big ? 16 : 12);
        c.clearClipRect();
    }
    drawValue(c, value, big ? 56 : 38, big ? 3.6f : 1.15f, color);
    fb::push(c, x, y);
}

void buttonFace(int x, int w, const char* label, bool enabled, bool lit, bool armed) {
    buttonface::draw(btnC, Palette{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok},
                     BTN_H, x, w, label, enabled, lit, armed);
}

void drawButton(int idx, const char* label, bool enabled, bool lit = false, bool armed = false) {
    char key[64];
    snprintf(key, sizeof(key), "%s|%d|%d|%d", label, enabled, lit, armed);
    if (!changed(btnCache[idx], key)) return;
    btnC.fillSprite(th->bg);
    buttonFace(8, BTN_W - 16, label, enabled, lit, armed);
    if (enabled) press::outline(btnC, 8, 8, BTN_W - 16, BTN_H - 16, 18, CONTENT_H, idx * BTN_W);
    fb::push(btnC, idx * BTN_W, BTN_Y);
}

// These secondary actions used to share a button with an immediate single tap.
void drawSplitButton(const char* primary, bool lit, const char* secondary, Action action) {
    bool armed = pending.armed(action, millis());
    char key[64];
    snprintf(key, sizeof(key), "%s|%d|%s|%d", primary, lit, secondary, armed);
    if (!changed(btnCache[3], key)) return;
    btnC.fillSprite(th->bg);
    constexpr int half = BTN_W / 2;
    buttonFace(8, half - 12, primary, true, lit, false);
    buttonFace(half + 4, half - 12, secondary, true, false, armed);
    press::outline(btnC, 8, 8, half - 12, BTN_H - 16, 18, CONTENT_H, 3 * BTN_W);
    press::outline(btnC, half + 4, 8, half - 12, BTN_H - 16, 18, CONTENT_H, 3 * BTN_W);
    fb::push(btnC, 3 * BTN_W, BTN_Y);
}

// The fifth button on the screens of the cycle: a left and a right arrow. Tap the left half for the
// previous screen and the right half for the next one.
void drawNavButton() {
    if (!changed(btnCache[4], "nav")) return;
    M5Canvas& c = btnC;
    c.fillSprite(th->bg);
    const int half = BTN_W / 2;
    const int top = 8, h = BTN_H - 16;
    const int cy = BTN_H / 2;
    for (int side = 0; side < 2; side++) {
        int x0 = side == 0 ? 8 : half + 4;
        int w = half - 12;
        c.fillRoundRect(x0, top, w, h, 18, th->btn);
        c.drawRoundRect(x0, top, w, h, 18, th->dim);
        int cx = x0 + w / 2;
        int dir = side == 0 ? -1 : 1;
        c.fillTriangle(cx + dir * 22, cy, cx - dir * 16, cy - 30, cx - dir * 16, cy + 30, th->btnText);
        press::outline(c, x0, top, w, h, 18, CONTENT_H, 4 * BTN_W);
    }
    fb::push(c, 4 * BTN_W, BTN_Y);
}

void drawRow(int idx, int y, const char* left, const char* right, uint16_t color, bool large = false) {
    char key[120];
    snprintf(key, sizeof(key), "%c%s|%s", large ? 'L' : 's', left, right);
    if (!changed(rowCache[idx], key)) return;
    rowC.fillSprite(th->bg);
    rowC.setTextSize(1);
    rowC.setFont(large ? &fonts::FreeSansBold18pt7b : &fonts::FreeSans12pt7b);
    // A long hint stays on one line; the bold 12 pt face still reads larger than the old text.
    if (large && rowC.textWidth(left) + rowC.textWidth(right) > W - 96)
        rowC.setFont(&fonts::FreeSansBold12pt7b);
    rowC.setTextColor(color);
    rowC.setTextDatum(middle_left);
    rowC.drawString(left, 24, ROW_H / 2);
    rowC.setTextDatum(middle_right);
    rowC.drawString(right, W - 24, ROW_H / 2);
    fb::push(rowC, 0, y);
}

// ---- top bar and buttons ---------------------------------------------------

struct Indicator {
    const char* text;
    uint16_t color;
};

void drawBarMessage(const char* text) {
    constexpr int width = BAR_MID_END - BAR_MID_X;
    constexpr int cx = BAR_MID_X + width / 2;
    barC.setClipRect(BAR_MID_X, 0, width, BAR_H - 1);
    if (barC.textWidth(text) > width) barC.setFont(&fonts::FreeSansBold9pt7b);
    if (barC.textWidth(text) <= width) {
        barC.drawString(text, cx, BAR_H / 2);
    } else {
        // Long laps and race notices can use two lines, but never cover the clock.
        char lines[80];
        strlcpy(lines, text, sizeof(lines));
        int len = strlen(lines), split = len / 2;
        for (int i = 0; i < len / 2; ++i) {
            if (lines[split - i] == ' ') { split -= i; break; }
            if (lines[split + i] == ' ') { split += i; break; }
        }
        barC.drawString(lines + split + (lines[split] == ' '), cx, 41);
        lines[split] = '\0';
        barC.drawString(lines, cx, 15);
    }
    barC.clearClipRect();
}

// The first splash precedes net/HR/remote/metrics initialisation. Show unknown
// values without touching the radios until the first loop.
void drawHeader(const metrics::View* v, const char* left = "", const char* mid = "", bool racing = false) {
    Indicator gps{"--", th->label}, ble = gps, wifi = gps, heart = gps, button = gps, battery = gps;
    char sats[8], bpm[8], level[8], clock[8] = "--:--";
    if (v) {
        if (!v->gpsConnected) gps = {i18n::pick("Off", "Uit"), th->warn};
        else if (!v->gpsFix) {
            if (v->sats > 0) {
                snprintf(sats, sizeof(sats), "%d", v->sats);
                gps = {sats, th->caution};
            } else gps = {i18n::pick("Search", "Zoeken"), th->accent};
        } else {
            snprintf(sats, sizeof(sats), "%d", v->sats);
            gps = {sats, th->ok};
        }

        const bool paused = hr::wifiPaused();
        const bool scanning = hr::diagnostics().scanning;
        const Indicator pause{i18n::pick("Pause", "Pauze"), th->caution};
        const Indicator pair{i18n::pick("Pair", "Koppel"), th->accent};
        if (paused) ble = pause;
        else if (scanning) ble = {"Scan", th->accent};
        else if (oarctl::busy() || v->hrConnected || v->hrState == hr::State::Connecting)
            ble = {i18n::pick("On", "Aan"), th->ok};
        else ble = {i18n::pick("Idle", "Rust"), th->label};

        switch (net::state()) {
            case net::State::Connected: wifi = {"OK", th->ok}; break;
            case net::State::Connecting: wifi = {i18n::pick("Joining", "Zoeken"), th->accent}; break;
            case net::State::Failed: wifi = {i18n::pick("Failed", "Fout"), th->warn}; break;
            case net::State::Off:
                if (net::setupActive()) wifi = {"AP", th->accent};
                else if (net::scanning()) wifi = {"Scan", th->accent};
                else if (paused) wifi = {"...", th->accent};
                else wifi = {i18n::pick("Off", "Uit"), th->label};
                break;
        }

        if (paused && (hr::hasSaved() || hr::pairing())) heart = pause;
        else if (v->hrConnected && v->hr > 0) {
            snprintf(bpm, sizeof(bpm), "%d", v->hr);
            heart = {bpm, th->ok};
        } else if (hr::pairing()) heart = pair;
        else if (v->hrState == hr::State::Scanning) heart = {"Scan", th->accent};
        else if (v->hrState == hr::State::Connecting || v->hrConnected) heart = {"...", th->caution};
        else if (hr::hasSaved()) heart = {i18n::pick("Lost", "Weg"), th->warn};

        // A saved button broadcasts presses; only an active scanner is listening.
        if (paused && (remote::hasSaved() || remote::pairing())) button = pause;
        else if (remote::pairing()) button = pair;
        else if (remote::hasSaved()) {
            if (scanning) button = {i18n::pick("Listen", "Luistert"), th->accent};
            else button = {i18n::pick("Saved", "Bekend"), th->label};
        }

        if (v->battery == -2) battery = {"USB", th->label};
        else if (v->battery >= 0) {
            snprintf(level, sizeof(level), "%d%%", v->battery);
            battery = {level, v->battery <= 10 ? th->warn : v->battery <= 25 ? th->caution : th->fg};
        }
    }
    if (rtclock::valid()) {
        time_t t = time(nullptr);
        tm l;
        localtime_r(&t, &l);
        strftime(clock, sizeof(clock), "%H:%M", &l);
    }

    bool running = v && v->state == metrics::State::Running;
    static char previous[256];
    char key[sizeof(previous)];
    snprintf(key, sizeof(key), "%s|%s|%s|%d%d%d|%s:%d|%s:%d|%s:%d|%s:%d|%s:%d|%s",
             left, mid, clock, racing, race.live, running, gps.text, gps.color, ble.text, ble.color, wifi.text,
             wifi.color, heart.text, heart.color, button.text, button.color, battery.text);
    if (!forceRedraw && !strcmp(previous, key)) return;
    strlcpy(previous, key, sizeof(previous));

    barC.fillSprite(th->bg);
    barC.drawFastHLine(0, BAR_H - 1, W, th->dim);
    barC.setTextSize(1);
    barC.setFont(&fonts::FreeSansBold18pt7b);
    barC.setTextColor(th->fg);
    barC.setTextDatum(middle_left);
    barC.setClipRect(CLOCK_X, 0, CLOCK_W, BAR_H - 1);
    barC.drawString(clock, CLOCK_X, BAR_H / 2);
    int leftX = CLOCK_X + barC.textWidth(clock) + 16;
    barC.clearClipRect();
#if SIM_MODE
    barC.setFont(&fonts::FreeSansBold9pt7b);
    barC.setTextColor(th->caution);
    barC.drawString("SIM", leftX, BAR_H / 2);
    leftX += barC.textWidth("SIM") + 12;
#endif
    int leftW = BAR_LEFT_END - leftX - 8;
    barC.setFont(&fonts::FreeSansBold12pt7b);
    if (racing) {
        barC.fillRoundRect(leftX - 6, 6, leftW + 4, BAR_H - 12, 10, race.live ? th->warn : th->accent);
        barC.setTextColor(race.live ? TFT_WHITE : th->bg);
    } else barC.setTextColor(running ? th->warn : th->label);
    barC.setTextDatum(middle_left);
    barC.setClipRect(leftX, 0, leftW, BAR_H - 1);
    if (barC.textWidth(left) > leftW) barC.setFont(&fonts::FreeSansBold9pt7b);
    barC.drawString(left, leftX, BAR_H / 2);
    barC.clearClipRect();
    barC.setTextDatum(middle_center);
    barC.setFont(&fonts::FreeSansBold12pt7b);
    barC.setTextColor(th->fg);
    drawBarMessage(mid);
    barC.setFont(&fonts::FreeSansBold9pt7b);
    constexpr icons::Icon glyphs[] = {icons::Icon::Locate, icons::Icon::Bluetooth, icons::Icon::Wifi,
                                      icons::Icon::Heart, icons::Icon::Fob};
    const Indicator slots[] = {gps, ble, wifi, heart, button, battery};
    for (int i = 0; i < STATUS_COUNT; ++i) {
        int x = STATUS_X + i * STATUS_W, cx = x + STATUS_W / 2;
        barC.setClipRect(x + 2, 0, STATUS_W - 4, BAR_H - 1);
        if (i < STATUS_COUNT - 1) icons::draw(barC, glyphs[i], cx, 17, 30, slots[i].color, th->bg);
        else icons::drawBattery(barC, cx, 17, 40, v ? v->battery : -1, battery.color, th->bg);
        barC.setTextColor(slots[i].color);
        barC.drawString(slots[i].text, cx, 43);
        barC.clearClipRect();
    }
    fb::push(barC, 0, 0);
}

void drawTopBar(const metrics::View& v) {
    char left[32], mid[80];
    switch (v.state) {
        case metrics::State::Ready: snprintf(left, sizeof(left), "%s", i18n::pick("READY", "KLAAR")); break;
        case metrics::State::Running:
            if (v.session >= 0) snprintf(left, sizeof(left), "REC  S%04d", v.session);
            else snprintf(left, sizeof(left), "%s", i18n::pick("RUNNING (no SD)", "ACTIEF (geen SD)"));
            break;
        case metrics::State::Stopped: snprintf(left, sizeof(left), "%s", i18n::pick("STOPPED", "GESTOPT")); break;
    }

    if (millis() < hintUntil) {
        snprintf(mid, sizeof(mid), "%s", hint);
    } else if (v.hasLap && millis() - v.lapShownMs < 6000) {
        char split[16], t[16];
        fmtSplit(split, sizeof(split), v.lastLap.avgSplit);
        fmtTime(t, sizeof(t), v.lastLap.time);
        int n = snprintf(mid, sizeof(mid), i18n::pick("LAP %d  %s  %.0f m  %s/500  %.0f spm",
                                                      "RONDE %d  %s  %.0f m  %s/500  %.0f spm"),
                         v.lastLap.number, t, v.lastLap.distance, split, v.lastLap.avgRate);
        if (v.lastLap.avgHr > 0 && n > 0 && n < (int)sizeof(mid))
            snprintf(mid + n, sizeof(mid) - n, "  %.0f bpm", v.lastLap.avgHr);
    } else {
        mid[0] = '\0';
    }

    const auto* offer = segments::get(raceStart.offered);
    bool racing = offer || raceTiles();
    if (offer) {
        strcpy(left, i18n::pick("RACE NEARBY", "RACE DICHTBIJ"));
        snprintf(mid, sizeof(mid), i18n::pick("%s   %.0f m to start", "%s   %.0f m tot start"), offer->name, offerMetres);
    } else if (raceStart.armed >= 0) {
        strcpy(left, i18n::pick("RACE ARMED", "RACE KLAAR"));
        snprintf(mid, sizeof(mid), i18n::pick("%s   Auto-start at line", "%s   Auto-start bij lijn"), segments::selectedName());
    } else if (race.live) {
        if (v.session >= 0) snprintf(left, sizeof(left), "RACE  S%04d", v.session);
        else strcpy(left, i18n::pick("RACE  NO SD", "RACE  GEEN SD"));
        if (!v.gpsFix) snprintf(mid, sizeof(mid), i18n::pick("NO GPS   %s", "GEEN GPS   %s"), race.name);
        else if (millis() >= hintUntil && !(v.hasLap && millis() - v.lapShownMs < 6000)) {
            char time[16];
            fmtTime(time, sizeof(time), v.elapsed);
            snprintf(mid, sizeof(mid), "%s   %s", race.name, time);
        }
    }

    drawHeader(&v, left, mid, racing);
}

bool separateWifiSetup() {
    return !net::setupActive() &&
           (net::connected() || net::state() == net::State::Connecting || net::hasStoredNetwork());
}

void drawMapsButtons() {
    mapsui::View mv = mapsui::view();
    drawButton(0, i18n::pick("LIBRARY", "BIBLIOTHEEK"), true, mv == mapsui::View::Library);
    drawButton(1, i18n::pick("DRAW AREA", "TEKEN GEBIED"), true, mv == mapsui::View::Draw);
    drawButton(2, i18n::pick("ON CARD", "OP SD-KAART"), true, mv == mapsui::View::OnCard);
    if (separateWifiSetup()) {
        const char* label = net::connected() ? i18n::pick("WIFI: ON", "WIFI: AAN")
                            : net::state() == net::State::Connecting ? "WIFI: ..." : i18n::pick("WIFI: OFF", "WIFI: UIT");
        drawSplitButton(label, net::connected(), i18n::pick("SETUP", "INSTELLEN"), Action::WifiSetup);
    } else {
        drawButton(3, net::setupActive() ? i18n::pick("CANCEL SETUP", "ANNULEER") : i18n::pick("WIFI SETUP", "WI-FI INSTELLEN"),
                   true, net::setupActive());
    }
    drawButton(4, i18n::pick("BACK", "TERUG"), true);
}

void drawButtons(const metrics::View& v) {
    using metrics::State;
    if (race.open) {
        drawButton(0, "", false);
        drawButton(1, "", false);
        drawButton(2, "", false);
        drawButton(3, "", false);
        drawButton(4, i18n::pick("DONE", "KLAAR"), true);
        return;
    }
    if (menuOpen) {
        drawButton(0, "", false);
        drawButton(1, "", false);
        drawButton(2, "", false);
        drawButton(3, "", false);
        drawButton(4, i18n::pick("CLOSE", "SLUIT"), true);
        return;
    }
    if (screen == Screen::Maps) {
        drawMapsButtons();
        return;
    }
    if (screen == Screen::Training) {
        for (int i = 0; i < BTN_COUNT; ++i) {
            trainingui::Button b = trainingui::button(i);
            drawButton(i, b.label, b.enabled, b.lit, b.confirm && pending.armed(Action::Stop, millis(), b.id));
        }
        return;
    }
    if (oarcontrolui::locked()) {
        for (int i = 0; i < 4; ++i) drawButton(i, "", false);
        drawButton(4, i18n::pick("BACK", "TERUG"), oarcontrolui::canBack());
        return;
    }
    const Settings& s = settings::get();
    bool running = v.state == State::Running, stopped = v.state == State::Stopped;
    bool armed = raceStart.armed >= 0;
    drawButton(0, armed ? i18n::pick("CANCEL RACE", "ANNULEER RACE") : running ? "STOP" : stopped ? i18n::pick("NEW", "NIEUW") : "START",
               true, false, running && pending.armed(Action::Stop, millis(), v.session));
    if (raceStart.offered >= 0) {
        drawButton(1, i18n::pick("ARM RACE", "RACE KLAARZETTEN"), true, true);
        drawButton(2, i18n::pick("SKIP", "SLA OVER"), true);
    } else if (screen == Screen::Map) {
        drawButton(1, i18n::pick("MAPS", "KAARTEN"), !running);
        drawButton(2, i18n::pick("SEGMENTS", "TRAJECTEN"), !race.live && !armed, segments::selected() >= 0);
    } else if (screen == Screen::Crew) {
        drawButton(1, i18n::pick("BOAT", "BOOT"), true);
        drawButton(2, i18n::tr(i18n::CrewSeats), true);
    } else if (screen == Screen::Sessions) {
        bool inner = sessionsui::reviewing() || sessionsui::editing();
        drawButton(1, i18n::pick("UPLOAD", "UPLOAD"), !inner && cloud::isSignedIn());
        drawButton(2, i18n::pick("CLEANUP", "OPRUIMEN"), !inner);
    } else if (screen == Screen::Home) {
        drawButton(1, running ? i18n::pick("LAP", "RONDE") : i18n::pick("TRAINING", "TRAINING"), true);
        if (stopped && !armed)
            drawButton(2, i18n::pick("RESET", "WISSEN"), true, false, pending.armed(Action::Reset, millis()));
        else
            drawButton(2, i18n::pick("OARS", "RIEMEN"), settings::get().advanced && crewAvailable());
    } else {
        drawButton(1, i18n::pick("LAP", "RONDE"), running);
        drawButton(2, i18n::pick("RESET", "WISSEN"), stopped && !armed, false, stopped && !armed && pending.armed(Action::Reset, millis()));
    }

    // Button 3 depends on the screen: picture-in-picture mode on Main, map orientation on Map.
    if (screen == Screen::Home) {
        const char* pip = s.pipMode == PipCamera ? "PIP: CAM"
                        : s.pipMode == PipMap ? i18n::pick("PIP: MAP", "PIP: KAART")
                                              : i18n::pick("PIP: OFF", "PIP: UIT");
        drawButton(3, pip, true, s.pipMode != PipOff);
    } else if (screen == Screen::Map) {
        drawButton(3, mapview::orientationName(s.mapOrientation), true,
                   s.mapOrientation != mapview::NorthUp);
    } else if (screen == Screen::Efficiency) {
        bool enabled = efficiency::strokeCount() > 0;
        drawButton(3, i18n::pick("CLEAR", "WIS"), enabled, false, enabled && pending.armed(Action::ClearEfficiency, millis()));
    } else if (screen == Screen::Stroke) {
        char crew[12];
        snprintf(crew, sizeof(crew), i18n::tr(i18n::CrewButton), settings::get().crew);
        drawSplitButton(crew, false, i18n::pick("CLEAR", "WIS"), Action::ClearStroke);
    } else if (screen == Screen::Crew) {
        drawButton(3, i18n::pick("SENSORS", "SENSOREN"), true);
    } else if (screen == Screen::Sessions) {
        bool inner = sessionsui::reviewing() || sessionsui::editing();
        drawButton(3, inner ? i18n::pick("BACK", "TERUG") : i18n::pick("RELOAD", "VERVERS"), true);
    } else {
        drawButton(3, "", false);
    }

    if (screen == Screen::Settings || screen == Screen::Gps || screen == Screen::Targets || screen == Screen::Segments ||
        screen == Screen::OarSeats) {
        drawButton(4, i18n::pick("BACK", "TERUG"), true);
        return;
    }
    drawNavButton();
}

// ---- main metrics screen ---------------------------------------------------

void drawSmallRow(const metrics::View& v);

// The first four slots in one row across the top (full-width PIP and the Map screen).
void drawTopTiles(const metrics::View& v) {
    for (int i = 0; i < 4; i++) drawSlot(i, i * SMALL_W, BAR_H, false, v);
}

void drawMain(const metrics::View& v) {
    const Settings& s = settings::get();
    bool hasPip = s.pipMode != PipOff;

    if (hasPip && s.camFull) {
        drawTopTiles(v);
        return;
    }
    if (hasPip) {
        drawSlot(0, BIG_W, BAR_H, true, v);
        drawSlot(1, BIG_W, BAR_H + BIG_H, true, v);
        drawSlot(2, 0, PIP_INFO_Y, false, v);
        drawSlot(3, SMALL_W, PIP_INFO_Y, false, v);
        drawSmallRow(v);
        return;
    }

    drawSlot(0, 0, BAR_H, true, v);
    drawSlot(1, BIG_W, BAR_H, true, v);
    drawSlot(2, 0, BAR_H + BIG_H, true, v);
    drawSlot(3, BIG_W, BAR_H + BIG_H, true, v);
    drawSmallRow(v);
}

void drawSmallRow(const metrics::View& v) {
    for (int i = 0; i < 4; i++) drawSlot(4 + i, i * SMALL_W, SMALL_Y, false, v);
}

// ---- efficiency screen -----------------------------------------------------

constexpr int EFF_RATE_LO = 16, EFF_RATE_HI = 40;

void drawEffChart(const efficiency::Summary& s) {
    M5Canvas& c = effC;
    c.fillSprite(th->bg);
    const int L = 64, R = EFF_CHART_W - 24, T = 44, B = EFF_H - 46;

    int n = efficiency::strokeCount();
    int first = max(0, n - 400);
    float lo = 1e9f, hi = 0;
    for (int i = first; i < n; i++) {
        float d = efficiency::stroke(i).dps;
        if (d > 0) lo = fminf(lo, d), hi = fmaxf(hi, d);
    }
    if (hi <= 0) {
        lo = 4, hi = 12;
    } else {
        lo = fmaxf(0, floorf(lo) - 1);
        hi = fmaxf(ceilf(hi) + 1, lo + 4);
    }
    auto X = [&](float r) { return (int)lroundf(L + (r - EFF_RATE_LO) * (R - L) / (EFF_RATE_HI - EFF_RATE_LO)); };
    auto Y = [&](float d) { return (int)lroundf(B - (d - lo) * (B - T) / (hi - lo)); };

    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextSize(1);
    c.setTextColor(th->label);
    c.setTextDatum(top_center);
    for (int r = EFF_RATE_LO; r <= EFF_RATE_HI; r += 2) {
        c.drawFastVLine(X(r), T, B - T, th->dim);
        char t[8];
        snprintf(t, sizeof(t), "%d", r);
        c.drawString(t, X(r), B + 6);
    }
    c.setTextDatum(middle_right);
    int step = hi - lo > 10 ? 2 : 1;
    for (int d = (int)ceilf(lo); d <= (int)hi; d += step) {
        c.drawFastHLine(L, Y(d), R - L, th->dim);
        char t[8];
        snprintf(t, sizeof(t), "%d", d);
        c.drawString(t, L - 8, Y(d));
    }

    c.setClipRect(L, T, R - L + 1, B - T + 1);
    // Lines of equal split: the same boat speed at a lower rate means longer, more efficient strokes.
    float split = s.dps > 0 && s.rate > 0 ? 500.0f / (s.dps * s.rate / 60.0f) : 130.0f;
    int base = (int)lroundf(split / 10.0f) * 10;
    c.setTextDatum(bottom_right);
    for (int k = -2; k <= 2; k++) {
        float sp = base + 10.0f * k;
        if (sp < 60) continue;
        float v = 500.0f / sp;
        int px = -1, py = -1, lx = -1, ly = -1;
        for (float r = EFF_RATE_LO; r <= EFF_RATE_HI; r += 0.25f) {
            int x = X(r), y = Y(v * 60.0f / r);
            if (px >= 0) c.drawLine(px, py, x, y, th->label);
            if (y >= T + 18 && y <= B) lx = x, ly = y;
            px = x, py = y;
        }
        if (lx >= 0) {
            char t[12];
            int sec = (int)sp;
            snprintf(t, sizeof(t), "%d:%02d", sec / 60, sec % 60);
            c.drawString(t, lx - 2, ly - 4);
        }
    }

    for (int i = first; i < n; i++) {
        const efficiency::Stroke& st = efficiency::stroke(i);
        if (st.dps <= 0) continue;
        c.fillCircle(X(st.rate), Y(st.dps), 3, i >= n - 30 ? th->fg : th->dim);
    }

    int px = -1, py = -1;
    for (int r = efficiency::MIN_RATE; r <= efficiency::MAX_RATE; r++) {
        float b = efficiency::bestAt(r);
        if (b <= 0) {
            px = -1;
            continue;
        }
        int x = X(r), y = Y(b);
        if (px >= 0)
            for (int o = -1; o <= 1; o++) c.drawLine(px, py + o, x, y + o, th->accent);
        c.fillCircle(x, y, 5, th->accent);
        px = x, py = y;
    }

    if (s.dps > 0) {
        int x = X(s.rate), y = Y(s.dps);
        c.fillCircle(x, y, 13, th->fg);
        c.fillCircle(x, y, 10, scoreColor(s.score));
    }
    c.clearClipRect();

    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(top_left);
    c.setTextColor(th->label);
    c.drawString(i18n::tr(i18n::EffMetres), 16, 10);
    c.setTextDatum(top_right);
    c.setTextColor(th->accent);
    c.drawString(i18n::tr(i18n::EffYourBest), R - 180, 10);
    c.setTextColor(th->label);
    c.drawString(i18n::tr(i18n::EffEqualSplit), R, 10);
    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextDatum(bottom_right);
    c.drawString(i18n::tr(i18n::EffRateAxis), R, EFF_H - 4);
    fb::push(c, 0, BAR_H);
}

// A horizontal gauge; `frac` is 0..1 along the track.
void effBar(M5Canvas& c, int y, float frac, uint16_t color) {
    const int x = 24, w = EFF_PANEL_W - 48, h = 22;
    c.drawRoundRect(x, y, w, h, 6, th->dim);
    int fw = (int)(fmaxf(0, fminf(1, frac)) * (w - 4));
    if (fw > 0) c.fillRoundRect(x + 2, y + 2, fw, h - 4, 4, color);
}

void effSection(M5Canvas& c, int y, const char* label, const char* value, uint16_t valueColor) {
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(top_left);
    c.setTextColor(th->label);
    c.drawString(label, 24, y);
    c.setTextDatum(top_right);
    c.setTextColor(valueColor);
    c.drawString(value, EFF_PANEL_W - 24, y);
}

void drawEffPanel(const efficiency::Summary& s) {
    M5Canvas& c = effP;
    c.fillSprite(th->bg);
    c.drawFastVLine(0, 0, EFF_H, th->dim);
    char a[48], b[64];

    effSection(c, 12, i18n::tr(i18n::EffTitle), "", th->fg);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(top_right);
    c.setTextColor(th->accent);
    c.drawString(i18n::code(), EFF_PANEL_W - 16, 8);
    uint16_t sc = scoreColor(s.score);
    if (s.score > 0) snprintf(a, sizeof(a), "%d", s.score);
    else snprintf(a, sizeof(a), "--");
    c.setFont(&fonts::Font7);
    c.setTextSize(2);
    c.setTextColor(sc);
    c.setTextDatum(middle_right);
    c.drawString(a, EFF_PANEL_W / 2 + 90, 100);
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.setTextSize(1);
    c.setTextDatum(middle_left);
    c.drawString("%", EFF_PANEL_W / 2 + 100, 112);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(top_center);
    c.setTextColor(th->label);
    if (s.score > 0) snprintf(b, sizeof(b), i18n::tr(i18n::EffOfBest), s.best, (int)lroundf(s.rate));
    else if (s.rate > 0) snprintf(b, sizeof(b), i18n::tr(i18n::EffLearningRate), (int)lroundf(s.rate));
    else snprintf(b, sizeof(b), "%s", i18n::tr(i18n::EffVsBest));
    if (c.textWidth(b) > EFF_PANEL_W - 32) c.setFont(&fonts::FreeSansBold12pt7b);
    c.drawString(b, EFF_PANEL_W / 2, 148);
    c.drawFastHLine(16, 194, EFF_PANEL_W - 32, th->dim);

    // Recovery:drive against the target band.
    const efficiency::RatioCheck& rc = s.ratioCheck;
    uint16_t rcol = adviceColor(rc);
    if (rc.target > 0) snprintf(a, sizeof(a), i18n::tr(i18n::EffAim), s.ratio, rc.target);
    else snprintf(a, sizeof(a), "--");
    effSection(c, 200, i18n::tr(i18n::EffRecDrive), a, rcol);
    const float RLO = 0.5f, RHI = 3.5f;
    const int bx = 24, bw = EFF_PANEL_W - 48, by = 236;
    auto rx = [&](float r) { return bx + (int)((fmaxf(RLO, fminf(RHI, r)) - RLO) / (RHI - RLO) * bw); };
    c.drawRoundRect(bx, by, bw, 22, 6, th->dim);
    if (rc.target > 0) {
        int b0 = rx(rc.target * (1 - efficiency::RATIO_TOLERANCE)), b1 = rx(rc.target * (1 + efficiency::RATIO_TOLERANCE));
        c.fillRect(b0, by + 2, b1 - b0, 18, th->dim);
        c.drawRect(b0, by + 2, b1 - b0, 18, th->ok);
        int mx = rx(s.ratio);
        c.fillRect(mx - 4, by - 6, 8, 34, rcol);
    }
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(top_center);
    c.setTextColor(rcol);
    c.drawString(efficiency::adviceWord(rc.advice), EFF_PANEL_W / 2, 270);
    c.drawFastHLine(16, 318, EFF_PANEL_W - 32, th->dim);

    // Check and bounce relative to this session's usual values (lower is better).
    auto usualSection = [&](int y, const char* label, float v, float usual) {
        if (v <= 0) snprintf(a, sizeof(a), "--");
        else if (usual > 0) snprintf(a, sizeof(a), i18n::tr(i18n::EffUsualMg), v, usual);
        else snprintf(a, sizeof(a), "%.0f mg", v);
        uint16_t col = usualColor(v, usual);
        effSection(c, y, label, a, col);
        float scale = usual > 0 ? 2 * usual : fmaxf(v, 1) * 1.5f;
        effBar(c, y + 36, v / scale, col);
    };
    usualSection(332, i18n::tr(i18n::EffCheck), s.checkMg, s.checkUsualMg);
    usualSection(414, i18n::tr(i18n::EffBounce), s.bounceMg, s.bounceUsualMg);
    fb::push(c, EFF_CHART_W, BAR_H);
}

void drawEfficiency(const metrics::View& v) {
    uint32_t ver = efficiency::version();
    if (!forceRedraw && ver == effVersion && millis() - lastEff < 1000) return;
    effVersion = ver;
    lastEff = millis();
    efficiency::Summary s = efficiency::summary(v.rate);
    drawEffChart(s);
    drawEffPanel(s);
    char right[32];
    int nStrokes = efficiency::strokeCount();
    snprintf(right, sizeof(right), i18n::tr(nStrokes == 1 ? i18n::StrokeOne : i18n::StrokeMany), nStrokes);
    drawRow(0, BTN_Y - ROW_H, s.hint, right, s.hintWarn ? th->caution : th->fg, true);
}

// ---- stroke anatomy screen ---------------------------------------------------

uint16_t strokeBand(int phase) {
    // Dark tints at night, pale ones by day, so the trace stays readable on top.
    static const uint16_t night[5] = {0x5042, 0x118E, 0x130C, 0x3306, 0x6202};
    static const uint16_t day[5] = {0xFD1C, 0xC55F, 0xB65F, 0xE61C, 0xFDD4};
    return (th == &NIGHT ? night : day)[phase];
}

// Green within 10% of the reference, orange within 25%, red beyond. `lower` means smaller is better.
uint16_t strokeVs(float now, float ref, bool lower, bool haveRef) {
    if (!haveRef || ref <= 0 || now <= 0) return th->fg;
    float ratio = lower ? now / ref : ref / now;
    return ratio <= 1.10f ? th->ok : ratio <= 1.25f ? th->caution : th->warn;
}

uint16_t strokeWorse(uint16_t a, uint16_t b) {
    auto rank = [&](uint16_t c) { return c == th->warn ? 3 : c == th->caution ? 2 : c == th->ok ? 1 : 0; };
    return rank(a) >= rank(b) ? a : b;
}

void drawStrokeChart(const anatomy::Summary& s) {
    M5Canvas& c = effC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    const int L = 58, R = EFF_CHART_W - 14;
    const int aT = 34, aB = 242, sT = 268, sB = 474;
    const float tLeft = -anatomy::PREROLL_S;

    if (!s.have) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_center);
        c.setTextColor(th->label);
        c.drawString(i18n::tr(i18n::StrokeTitle), EFF_CHART_W / 2, EFF_H / 2 - 24);
        c.setFont(&fonts::FreeSans12pt7b);
        c.drawString(i18n::tr(i18n::StrokeWaitPhases), EFF_CHART_W / 2, EFF_H / 2 + 16);
        fb::push(c, 0, BAR_H);
        return;
    }

    const float tRight = fmaxf(0.8f, s.driveS + s.recS);
    auto X = [&](float t) { return L + (int)lroundf((t - tLeft) / (tRight - tLeft) * (R - L)); };

    float aLo = 0, aHi = 0;
    auto acc = [&](float v) { aLo = fminf(aLo, v); aHi = fmaxf(aHi, v); };
    for (int i = 0; i < anatomy::PREROLL_N; i++) acc(s.preroll[i]);
    for (int i = 0; i < anatomy::BINS; i++) acc(s.accel[i]);
    if (s.haveRef) {
        for (int i = 0; i < anatomy::PREROLL_N; i++) acc(s.refPreroll[i]);
        for (int i = 0; i < anatomy::BINS; i++) acc(s.refAccel[i]);
    }
    float aPad = 0.10f * (aHi - aLo) + 0.04f;
    aLo -= aPad;
    aHi += aPad;

    float vLo = 1e9f, vHi = -1e9f;
    auto vel = [&](float v) { vLo = fminf(vLo, v); vHi = fmaxf(vHi, v); };
    for (int i = 0; i < anatomy::PREROLL_N + anatomy::BINS; i++) vel(s.speed[i]);
    for (int i = 0; i < s.gpsN; i++) vel(s.gpsV[i]);
    if (vHi < vLo) {
        vLo = -0.4f;
        vHi = 0.4f;
    }
    float vPad = 0.12f * (vHi - vLo) + 0.05f;
    vLo -= vPad;
    vHi += vPad;

    auto Ya = [&](float g) { return (int)lroundf(aB - (g - aLo) / (aHi - aLo) * (aB - aT)); };
    auto Yv = [&](float v) { return (int)lroundf(sB - (v - vLo) / (vHi - vLo) * (sB - sT)); };

    if (s.now.valid) {
        // The catch phase starts at the catch. The slowing before it is the approach
        // of the stroke before, so it gets the approach colour and no second label.
        const float edge[7] = {fminf(s.bounds.catch0, 0.0f), 0.0f, s.bounds.catch1, s.bounds.finish,
                                s.bounds.finishEnd, s.bounds.approach, s.bounds.interval};
        const int phase[6] = {4, 0, 1, 2, 3, 4};
        const char* name[5] = {i18n::tr(i18n::PhaseCatch), i18n::tr(i18n::PhaseDrive),
                                i18n::tr(i18n::PhaseFinish), i18n::tr(i18n::PhaseRun),
                                i18n::tr(i18n::PhaseApproach)};
        c.setFont(&fonts::FreeSans9pt7b);
        c.setTextDatum(top_center);
        for (int p = 0; p < 6; p++) {
            float u0 = fmaxf(tLeft, edge[p]), u1 = fminf(tRight, edge[p + 1]);
            if (u1 - u0 < 0.02f) continue;
            int x0 = X(u0), x1 = X(u1);
            c.fillRect(x0, aT, x1 - x0, sB - aT, strokeBand(phase[p]));
            if (p > 0 && x1 - x0 > c.textWidth(name[phase[p]]) + 6) {
                c.setTextColor(th->fg);
                c.drawString(name[phase[p]], (x0 + x1) / 2, aT + 3);
            }
        }
    }

    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextColor(th->label);
    c.setTextDatum(middle_right);
    for (float g : {aLo, 0.0f, aHi}) {
        if (g < aLo - 0.01f || g > aHi + 0.01f) continue;
        int y = Ya(g);
        c.drawFastHLine(L, y, R - L, g == 0 ? th->label : th->dim);
        char t[12];
        snprintf(t, sizeof(t), "%+.1f", g);
        if (y > aT + 8 && y < aB - 8) c.drawString(t, L - 4, y);
    }
    c.drawFastHLine(L, Yv(vLo), R - L, th->dim);
    c.drawFastHLine(L, Yv(vHi), R - L, th->dim);
    float vMid = (vLo + vHi) * 0.5f;
    c.drawFastHLine(L, Yv(vMid), R - L, th->dim);
    char t[16];
    snprintf(t, sizeof(t), "%.1f", vMid);
    c.drawString(t, L - 4, Yv(vMid));

    int xCatch = X(0), xFinish = X(s.driveS);
    c.drawFastVLine(xCatch, aT, sB - aT, th->ok);
    c.drawFastVLine(xFinish, aT, sB - aT, TFT_CYAN);

    auto trace = [&](const float* preroll, const float* accel, const float* speed, uint16_t color, bool accelTrace) {
        int prevX = -1, prevY = -1;
        for (int i = 0; i < anatomy::PREROLL_N + anatomy::BINS; i++) {
            float time = i < anatomy::PREROLL_N ? anatomy::prerollTime(i)
                                                 : anatomy::binTime(i - anatomy::PREROLL_N, s.driveS, s.recS);
            float value = speed ? speed[i] : (i < anatomy::PREROLL_N ? preroll[i] : accel[i - anatomy::PREROLL_N]);
            int x = X(time), y = accelTrace ? Ya(value) : Yv(value);
            if (prevX >= 0) {
                c.drawLine(prevX, prevY, x, y, color);
                if (color == th->accent) c.drawLine(prevX, prevY + 1, x, y + 1, color);
            }
            prevX = x;
            prevY = y;
        }
    };

    c.setClipRect(L, aT, R - L + 1, aB - aT + 1);
    if (s.haveRef) trace(s.refPreroll, s.refAccel, nullptr, th->label, true);
    trace(s.preroll, s.accel, nullptr, th->accent, true);
    c.clearClipRect();

    c.setClipRect(L, sT, R - L + 1, sB - sT + 1);
    trace(nullptr, nullptr, s.speed, th->accent, false);
    for (int i = 0; i < s.gpsN; i++) {
        int x = X(s.gpsT[i]), y = Yv(s.gpsV[i]);
        if (x >= L && x <= R) c.fillCircle(x, y, 3, th->fg);
    }
    c.clearClipRect();

    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextDatum(top_center);
    c.setTextColor(th->label);
    for (float tick = 0; tick <= tRight + 0.01f; tick += 0.5f) {
        int x = X(tick);
        c.drawFastVLine(x, sB, 4, th->dim);
        snprintf(t, sizeof(t), "%.1f", tick);
        c.drawString(t, x, sB + 4);
    }

    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(top_left);
    c.setTextColor(th->fg);
    c.drawString(i18n::tr(i18n::StrokeTitle), 12, 6);
    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextDatum(top_right);
    int lx = R;
    const char* legend[] = {i18n::tr(i18n::LegGps), i18n::tr(i18n::LegRef), i18n::tr(i18n::LegNow),
                            i18n::tr(i18n::LegFinish), i18n::tr(i18n::LegCatch)};
    const uint16_t legendColor[] = {th->fg, th->label, th->accent, TFT_CYAN, th->ok};
    for (int i = 0; i < 5; i++) {
        if (i == 0 && s.gpsN == 0) continue;
        if (i == 1 && !s.haveRef) continue;
        c.setTextColor(legendColor[i]);
        c.drawString(legend[i], lx, 8);
        lx -= c.textWidth(legend[i]) + 14;
    }
    fb::push(c, 0, BAR_H);
}

void drawStrokePanel(const anatomy::Summary& s) {
    M5Canvas& c = effP;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    c.drawFastVLine(0, 0, EFF_H, th->dim);

    char value[32], caption[64];
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(top_left);
    c.setTextColor(th->fg);
    if (s.have && s.rate > 0) snprintf(value, sizeof(value), "%d spm", (int)lroundf(s.rate));
    else snprintf(value, sizeof(value), "--");
    c.drawString(value, 24, 8);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(top_right);
    c.setTextColor(th->accent);
    c.drawString(i18n::code(), EFF_PANEL_W - 16, 8);
    c.setFont(&fonts::FreeSans12pt7b);
    c.setTextDatum(top_right);
    c.setTextColor(th->label);
    const char* vs = !s.have ? i18n::tr(i18n::StrokeWaiting)
                     : !s.haveRef ? i18n::tr(i18n::StrokeLearning)
                     : s.vsBest   ? i18n::tr(i18n::StrokeVsBest)
                                  : i18n::tr(i18n::StrokeVsUsual);
    c.setTextDatum(top_left);
    if (s.samples > 0) snprintf(caption, sizeof(caption), i18n::tr(i18n::StrokeAverage), s.samples);
    else snprintf(caption, sizeof(caption), "%s", i18n::tr(i18n::StrokeNone));
    c.drawString(caption, 24, 44);
    c.setTextDatum(top_right);
    c.drawString(vs, EFF_PANEL_W - 20, 44);
    c.drawFastHLine(16, 70, EFF_PANEL_W - 32, th->dim);

    const int rows = s.crew > 1 ? 6 : 5;
    const int rowY0 = 78;
    const int pitch = (EFF_H - rowY0 - 4) / rows;
    int rowY = rowY0;

    auto gauge = [&](const char* label, int phase, const char* val, const char* cap, uint16_t color, float frac,
                      float refFrac) {
        if (phase >= 0) c.fillRoundRect(20, rowY + 4, 12, 12, 2, strokeBand(phase));
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(top_left);
        c.setTextColor(th->label);
        c.drawString(label, phase >= 0 ? 40 : 20, rowY);
        c.setTextDatum(top_right);
        c.setTextColor(color);
        c.drawString(val, EFF_PANEL_W - 20, rowY);
        const int bx = 20, bw = EFF_PANEL_W - 40, bh = 14;
        int by = rowY + 26;
        c.drawRoundRect(bx, by, bw, bh, 4, th->dim);
        int fw = (int)(fmaxf(0, fminf(1.0f, frac)) * (bw - 4));
        if (fw > 0) c.fillRoundRect(bx + 2, by + 2, fw, bh - 4, 3, color);
        if (refFrac > 0.02f && refFrac < 1.15f) {
            int rx = bx + (int)(fminf(1.0f, refFrac) * (bw - 4));
            c.drawFastVLine(rx, by - 3, bh + 6, th->fg);
        }
        c.setFont(&fonts::FreeSans12pt7b);
        c.setTextDatum(top_left);
        c.setTextColor(th->label);
        c.drawString(cap, 20, rowY + 44);
        rowY += pitch;
    };

    const anatomy::Features& now = s.now;
    const anatomy::Features& ref = s.ref;
    bool ok = s.now.valid;
    auto scaleOf = [&](float refV, float fallback) { return s.haveRef && refV > 0 ? refV * 1.8f : fallback; };

    if (!ok) snprintf(value, sizeof(value), "--"), snprintf(caption, sizeof(caption), "");
    else snprintf(value, sizeof(value), "%d ms", (int)lroundf(now.catchWidthS * 1000));
    if (ok) snprintf(caption, sizeof(caption), i18n::tr(i18n::CapCatch), now.catchDepthG, now.catchLoss);
    float catchScale = scaleOf(ref.catchWidthS, 0.30f);
    gauge(i18n::tr(i18n::PhaseCatch), 0, value, caption, strokeVs(now.catchWidthS, ref.catchWidthS, true, s.haveRef && ok),
          ok ? now.catchWidthS / catchScale : 0, s.haveRef ? ref.catchWidthS / catchScale : 0);

    uint16_t driveColor = th->fg;
    if (ok) {
        uint16_t gain = strokeVs(now.driveGain, ref.driveGain, false, s.haveRef);
        uint16_t peak = th->fg;
        if (s.haveRef) {
            float d = fabsf(now.drivePeakPct - ref.drivePeakPct);
            peak = d <= 0.10f ? th->ok : d <= 0.20f ? th->caution : th->warn;
        }
        driveColor = strokeWorse(gain, peak);
        snprintf(value, sizeof(value), "+%.2f m/s", now.driveGain);
        snprintf(caption, sizeof(caption), i18n::tr(i18n::CapDrive), (int)lroundf(now.drivePeakPct * 100), now.driveSagG);
    } else {
        snprintf(value, sizeof(value), "--");
        caption[0] = 0;
    }
    float driveScale = scaleOf(ref.driveGain, 1.2f);
    gauge(i18n::tr(i18n::PhaseDrive), 1, value, caption, driveColor, ok ? now.driveGain / driveScale : 0,
          s.haveRef ? ref.driveGain / driveScale : 0);

    uint16_t finishColor = th->fg;
    if (ok) {
        finishColor = strokeWorse(strokeVs(now.fallTimeS, ref.fallTimeS, true, s.haveRef),
                                   strokeVs(now.releaseDipG, ref.releaseDipG, true, s.haveRef));
        snprintf(value, sizeof(value), "%d ms", (int)lroundf(now.fallTimeS * 1000));
        snprintf(caption, sizeof(caption), i18n::tr(i18n::CapFinish), now.releaseDipG);
    } else {
        snprintf(value, sizeof(value), "--");
        caption[0] = 0;
    }
    float fallScale = scaleOf(ref.fallTimeS, 0.30f);
    gauge(i18n::tr(i18n::PhaseFinish), 2, value, caption, finishColor, ok ? now.fallTimeS / fallScale : 0,
          s.haveRef ? ref.fallTimeS / fallScale : 0);

    if (ok) {
        snprintf(value, sizeof(value), "%d mg", (int)lroundf(now.runUnevenMg));
        snprintf(caption, sizeof(caption), i18n::tr(i18n::CapRun), now.speedPeakS);
    } else {
        snprintf(value, sizeof(value), "--");
        caption[0] = 0;
    }
    // How unevenly the boat glides: lower is a steadier run.
    float runScale = scaleOf(ref.runUnevenMg, 40.0f);
    gauge(i18n::tr(i18n::PhaseRun), 3, value, caption, strokeVs(now.runUnevenMg, ref.runUnevenMg, true, s.haveRef && ok),
          ok ? now.runUnevenMg / runScale : 0, s.haveRef ? ref.runUnevenMg / runScale : 0);

    if (ok) {
        snprintf(value, sizeof(value), "%.2f s", now.approachLeadS);
        snprintf(caption, sizeof(caption), i18n::tr(i18n::CapApproach), now.approachLoss);
    } else {
        snprintf(value, sizeof(value), "--");
        caption[0] = 0;
    }
    float leadScale = scaleOf(ref.approachLeadS, 0.50f);
    gauge(i18n::tr(i18n::PhaseApproach), 4, value, caption, strokeVs(now.approachLeadS, ref.approachLeadS, true, s.haveRef && ok),
          ok ? now.approachLeadS / leadScale : 0, s.haveRef ? ref.approachLeadS / leadScale : 0);

    if (s.crew > 1) {
        uint16_t col = th->fg;
        if (ok) {
            uint16_t notches = th->fg;
            if (s.haveRef && now.notches >= ref.notches + 0.8f) notches = th->warn;
            else if (s.haveRef) notches = th->ok;
            col = strokeWorse(strokeVs(now.catchWidthS, ref.catchWidthS, true, s.haveRef), notches);
            snprintf(value, sizeof(value), "%d ms", (int)lroundf(now.catchWidthS * 1000));
            if (now.notches < 1.5f) snprintf(caption, sizeof(caption), "%s", i18n::tr(i18n::CapNotch));
            else snprintf(caption, sizeof(caption), i18n::tr(i18n::CapNotches), now.notches);
        } else {
            snprintf(value, sizeof(value), "--");
            caption[0] = 0;
        }
        gauge(i18n::tr(i18n::PhaseTogether), -1, value, caption, col, ok ? now.catchWidthS / catchScale : 0,
              s.haveRef ? ref.catchWidthS / catchScale : 0);
    }
    fb::push(c, EFF_CHART_W, BAR_H);
}

void drawStroke(const metrics::View& v) {
    uint32_t ver = anatomy::version();
    if (!forceRedraw && ver == strokeVersion && millis() - lastStroke < 1000) return;
    strokeVersion = ver;
    lastStroke = millis();
    const anatomy::Summary& s = anatomy::summary(v.rate);
    drawStrokeChart(s);
    drawStrokePanel(s);
    char right[32];
    snprintf(right, sizeof(right), i18n::tr(s.samples == 1 ? i18n::StrokeOne : i18n::StrokeMany), s.samples);
    drawRow(0, BTN_Y - ROW_H, s.hint, right, s.hintWarn ? th->caution : th->fg, true);
}

// ---- live plot screen ------------------------------------------------------

int plotY(float g) {
    float y = PLOT_H / 2 - g * (PLOT_H / 2 - 10) / PLOT_RANGE_G;
    return (int)fmaxf(0, fminf(PLOT_H - 1, y));
}

void drawPlot(const metrics::View& v) {
    if (millis() - lastPlot >= 80 || forceRedraw) {
        lastPlot = millis();
        int n = imu::copyPlot(plotBuf, PLOT_POINTS);
        plotC.fillSprite(th->bg);
        plotC.setFont(&fonts::FreeSans9pt7b);
        plotC.setTextSize(1);
        plotC.setTextDatum(middle_left);
        plotC.setTextColor(th->label);
        for (float g : {-0.5f, -0.25f, 0.0f, 0.25f, 0.5f}) {
            int y = plotY(g);
            plotC.drawFastHLine(0, y, W, g == 0 ? th->label : th->dim);
            char lbl[12];
            snprintf(lbl, sizeof(lbl), "%+.2f g", g);
            plotC.drawString(lbl, 6, y - 10);
        }
        for (int i = 0; i < n; i++) {
            int x = i * (W - 1) / (PLOT_POINTS - 1);
            if (plotBuf[i].flags & 1) plotC.drawFastVLine(x, 0, PLOT_H, th->ok);
            if (plotBuf[i].flags & 2) plotC.drawFastVLine(x, PLOT_H / 2 - 40, 80, TFT_CYAN);
        }
        for (int i = 1; i < n; i++) {
            int x0 = (i - 1) * (W - 1) / (PLOT_POINTS - 1), x1 = i * (W - 1) / (PLOT_POINTS - 1);
            plotC.drawLine(x0, plotY(plotBuf[i - 1].threshold), x1, plotY(plotBuf[i].threshold), th->warn);
            int y0 = plotY(plotBuf[i - 1].surge), y1 = plotY(plotBuf[i].surge);
            plotC.drawLine(x0, y0, x1, y1, th->accent);
            plotC.drawLine(x0, y0 + 1, x1, y1 + 1, th->accent);
        }
        plotC.setFont(&fonts::FreeSansBold12pt7b);
        plotC.setTextDatum(top_right);
        int lx = W - 12;
        const std::pair<const char*, uint16_t> legend[] = {
            {i18n::pick("finish", "uitpik"), TFT_CYAN},
            {i18n::pick("catch   ", "inpik   "), th->ok},
            {i18n::pick("threshold   ", "drempel   "), th->warn},
            {i18n::pick("surge (g)   ", "versn (g)   "), th->accent}};
        for (const auto& item : legend) {
            plotC.setTextColor(item.second);
            plotC.drawString(item.first, lx, 8);
            lx -= plotC.textWidth(item.first);
        }
        char rec[64];
        plotC.setTextDatum(top_left);
        if (v.state == metrics::State::Running && v.session >= 0) {
            snprintf(rec, sizeof(rec), "REC S%04d%s", v.session, logger::rawActive() ? i18n::pick("   raw IMU 100 Hz", "   ruwe IMU 100 Hz") : "");
            plotC.setTextColor(th->warn);
        } else if (v.state == metrics::State::Running) {
            snprintf(rec, sizeof(rec), "%s", i18n::pick("NOT RECORDING: no SD card", "NEEMT NIET OP: geen SD-kaart"));
            plotC.setTextColor(th->warn);
        } else {
            snprintf(rec, sizeof(rec), "%s", i18n::pick("Press START to record", "Druk op START om op te nemen"));
            plotC.setTextColor(th->label);
        }
        plotC.drawString(rec, 12, 8);
        fb::push(plotC, 0, BAR_H);
    }

    imu::Live l = imu::live();
    char a[96], b[96];
    snprintf(a, sizeof(a), i18n::pick("IMU %.1f Hz  overruns %lu   axis (%+.2f %+.2f %+.2f) sign %+d", "IMU %.1f Hz  gemist %lu   as (%+.2f %+.2f %+.2f) teken %+d"), l.sampleHz,
             (unsigned long)l.overruns, l.axis[0], l.axis[1], l.axis[2], l.sign);
    snprintf(b, sizeof(b), i18n::pick("rms %.3f g   threshold %.3f g   skew %+.2f", "rms %.3f g   drempel %.3f g   scheefheid %+.2f"), l.rms, l.threshold, l.skew);
    drawRow(0, BAR_H + PLOT_H, a, b, th->fg);
    snprintf(a, sizeof(a), i18n::pick("rate %.1f spm   strokes %lu   check %.0f mg   bounce %.0f mg", "tempo %.1f spm   slagen %lu   check %.0f mg   stuiter %.0f mg"), l.rate,
             (unsigned long)l.strokes, v.checkMg, v.bounceMg);
    snprintf(b, sizeof(b), i18n::pick("GPS %.2f m/s   fused %s%.2f m/s   log drops %lu", "GPS %.2f m/s   fusie %s%.2f m/s   gemist %lu"), v.speed,
             l.fusionActive ? "" : i18n::pick("(off) ", "(uit) "), l.fusedSpeed, (unsigned long)logger::dropped());
    drawRow(1, BAR_H + PLOT_H + ROW_H, a, b, th->fg);
}

// ---- settings screen -------------------------------------------------------

enum SettingRow { S_AUTO, S_K, S_FLOOR, S_RAW, S_FUSION, S_RATIO, S_CAM_MIRROR, S_THEME, S_FLIP, S_BRIGHT, S_HR, S_GPS, S_REMOTE, S_OARS, S_LANG, S_RESTART, S_POWEROFF, S_COUNT };
constexpr int SET_TAB_H = 72, SET_ROW_H = 90, SET_ROWS = 5;
constexpr int SET_ICON = 74, SET_PLUS_X = W - 20 - SET_ICON, SET_MINUS_X = SET_PLUS_X - 16 - SET_ICON;
constexpr int SET_SWITCH_W = 130, SET_SWITCH_H = 60, SET_TEXT_BTN_W = 190;

struct SettingsTab {
    const char* name;
    // Per screen row the setting in the left half, or in the whole row when the second is -1. Two settings share a
    // row, each in half the width. -1, -1 = empty row.
    int rows[SET_ROWS][2];
};
constexpr SettingsTab SET_TABS[] = {
    {"STROKE", {{S_AUTO, -1}, {S_K, -1}, {S_FLOOR, -1}, {S_RATIO, -1}, {-1, -1}}},
    {"DISPLAY", {{S_THEME, S_BRIGHT}, {S_FLIP, S_CAM_MIRROR}, {S_LANG, -1}, {S_REMOTE, -1}, {-1, -1}}},
    {"SENSORS", {{S_HR, -1}, {S_FUSION, -1}, {S_RAW, -1}, {S_GPS, -1}, {S_OARS, -1}}},
    {"WIFI", {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}}},
    {"ACCOUNT", {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}}},
    {"SYSTEM", {{S_RESTART, S_POWEROFF}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}}},
};
constexpr int SET_TAB_COUNT = sizeof(SET_TABS) / sizeof(SET_TABS[0]);
constexpr int TAB_WIFI = 3, TAB_ACCOUNT = 4, TAB_SYSTEM = 5;
constexpr int WIFI_ROW = 68;
constexpr int WIFI_HEAD = 90;
constexpr int WIFI_SUB = 52;
int settingsTab = 0;
Cache setTabCache, setRowCache[SET_ROWS], wifiCache, acctCache;
bool wifiEditing = false;
enum class AcctEdit : uint8_t { None, Email, Code, Url, Owner } acctEdit = AcctEdit::None;
char acctEmail[96] = "";
char acctCode[16] = "";
char wifiJoin[33] = "";
int wifiScroll = 0;
int wifiDragY = 0;
int wifiScroll0 = 0;

int wifiListTop() { return SET_TAB_H + WIFI_HEAD + WIFI_SUB; }
int wifiMaxScroll() {
    int extra = net::apCount() * WIFI_ROW - ((BTN_Y - BAR_H) - wifiListTop());
    return extra > 0 ? extra : 0;
}

bool isNumeric(int row) { return row == S_K || row == S_FLOOR || row == S_RATIO || row == S_BRIGHT; }

bool isPowerRow(int row) { return row == S_RESTART || row == S_POWEROFF; }
Action powerAction(int row) { return row == S_RESTART ? Action::Restart : Action::PowerOff; }
bool powerArmed(int row) { return pending.armed(powerAction(row), millis()); }

const char* oarSideName(oars::Side side) {
    return side == oars::Side::Port ? i18n::pick("PORT", "BAKBOORD")
         : side == oars::Side::Starboard ? i18n::pick("STARBOARD", "STUURBOORD")
                                         : i18n::pick("SINGLE", "RIEM");
}

const char* settingsTabName(int i) {
    switch (i) {
        case 0: return i18n::pick("STROKE", "SLAG");
        case 1: return i18n::pick("DISPLAY", "SCHERM");
        case 2: return i18n::pick("SENSORS", "SENSOREN");
        case 3: return "WIFI";
        case 4: return "ACCOUNT";
        case 5: return i18n::pick("SYSTEM", "SYSTEEM");
        default: return SET_TABS[i].name;
    }
}

// On/off rows whose button shows the state itself (lit when on).
int switchState(int row) {
    const Settings& s = settings::get();
    switch (row) {
        case S_AUTO: return s.autoThreshold;
        case S_RAW: return s.rawLog;
        case S_FUSION: return s.fusion;
        case S_CAM_MIRROR: return s.camMirror;
        case S_FLIP: return s.flip;
        default: return -1;
    }
}

void settingText(int row, char* label, size_t ln, char* value, size_t vn) {
    const Settings& s = settings::get();
    switch (row) {
        case S_AUTO:
            snprintf(label, ln, "%s", i18n::pick("Automatic catch threshold", "Automatische inpikdrempel"));
            snprintf(value, vn, "%s", s.autoThreshold ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT"));
            break;
        case S_K:
            snprintf(label, ln, "%s", i18n::pick("Catch threshold factor (x RMS)", "Inpikdrempel factor (x RMS)"));
            if (s.autoThreshold) snprintf(value, vn, "AUTO");
            else snprintf(value, vn, "%.1f", s.thresholdK);
            break;
        case S_FLOOR:
            snprintf(label, ln, "%s", i18n::pick("Catch threshold floor", "Minimale inpikdrempel"));
            if (s.autoThreshold) snprintf(value, vn, "AUTO");
            else snprintf(value, vn, "%.2f g", s.thresholdFloorG);
            break;
        case S_RAW:
            snprintf(label, ln, "%s", i18n::pick("Raw IMU logging (100 Hz)", "Ruwe IMU-logging (100 Hz)"));
            snprintf(value, vn, "%s", s.rawLog ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT"));
            break;
        case S_FUSION:
            snprintf(label, ln, "%s", i18n::pick("GPS+IMU fusion for distance/stroke", "GPS+IMU fusie voor meters/slag"));
            snprintf(value, vn, "%s", s.fusion ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT"));
            break;
        case S_RATIO:
            snprintf(label, ln, "%s", i18n::pick("Rec:drive target shift (2.5 at 20 spm)", "Op:haal doelverschuiving (2.5 bij 20 spm)"));
            snprintf(value, vn, "%+.1f", s.ratioShift);
            break;
        case S_CAM_MIRROR:
            snprintf(label, ln, "%s", i18n::pick("Camera mirror", "Camera spiegelen"));
            snprintf(value, vn, "%s", s.camMirror ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT"));
            break;
        case S_THEME:
            snprintf(label, ln, "%s", i18n::pick("Theme", "Thema"));
            snprintf(value, vn, "%s", s.dayTheme ? i18n::pick("LIGHT", "LICHT") : i18n::pick("DARK", "DONKER"));
            break;
        case S_FLIP:
            snprintf(label, ln, "%s", i18n::pick("Rotate screen 180", "Scherm 180 draaien"));
            snprintf(value, vn, "%s", s.flip ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT"));
            break;
        case S_BRIGHT:
            snprintf(label, ln, "%s", i18n::pick("Brightness", "Helderheid"));
            snprintf(value, vn, "%d%%", s.brightness * 100 / 255);
            break;
        case S_LANG:
            snprintf(label, ln, "%s", i18n::pick("Language", "Taal"));
            snprintf(value, vn, "%s", i18n::tr(i18n::LangName));
            break;
        case S_RESTART: snprintf(label, ln, "%s", i18n::pick("Restart", "Herstart")); value[0] = 0; break;
        case S_POWEROFF: snprintf(label, ln, "%s", i18n::pick("Power off", "Uitschakelen")); value[0] = 0; break;
        case S_HR:
            snprintf(label, ln, "%s", i18n::pick("Heart rate sensor (Bluetooth)", "Hartslagsensor (Bluetooth)"));
            if (hr::pairing()) snprintf(value, vn, "SCAN...");
            else if (hr::hasSaved()) snprintf(value, vn, "%s", hr::get().name);
            else snprintf(value, vn, "%s", i18n::pick("NONE", "GEEN"));
            break;
        case S_REMOTE: {
            snprintf(label, ln, "%s", i18n::pick("Shelly BLU button (Bluetooth)", "Shelly BLU-knop (Bluetooth)"));
            if (remote::pairing()) snprintf(value, vn, "%s", i18n::pick("PRESS BUTTON", "DRUK KNOP"));
            else if (remote::hasSaved()) remote::name(value, vn);
            else snprintf(value, vn, "%s", i18n::pick("NONE", "GEEN"));
            break;
        }
        case S_OARS: {
            snprintf(label, ln, "%s", i18n::pick("Oar sensors (StickS3, experimental)", "Riemsensoren (StickS3, experimenteel)"));
            oars::View ov = oars::view();
            if (ov.pairingSeat >= 0)
                snprintf(value, vn, "%d %s...", ov.pairingSeat + 1, oarSideName(ov.pairingSide));
            else if (ov.sensors > 0) snprintf(value, vn, "%d/%d ONLINE", ov.sensorsOnline, ov.sensors);
            else snprintf(value, vn, "%s", i18n::pick("NONE", "GEEN"));
            break;
        }
        case S_GPS: {
            gps::Snapshot g = gps::get();
            snprintf(label, ln, "GPS");
            if (!g.connected && g.scanning) snprintf(value, vn, "%s", i18n::pick("SCANNING", "SCANNEN"));
            else if (!g.connected) snprintf(value, vn, "%s", i18n::pick("NO LINK", "GEEN LINK"));
            else if (g.fix) snprintf(value, vn, "FIX");
            else if (g.sats > 0) snprintf(value, vn, "%d SATS", g.sats);
            else snprintf(value, vn, "%s", i18n::pick("SEARCHING", "ZOEKEN"));
            break;
        }
    }
}

const char* settingButton(int row) {
    if (row == S_GPS || row == S_OARS) return i18n::pick("OPEN", "OPENEN");
    if (row == S_LANG) return i18n::pick("CHANGE", "WIJZIG");
    if (isPowerRow(row))
        return powerArmed(row) ? i18n::pick("CONFIRM", "BEVESTIG")
             : row == S_RESTART ? i18n::pick("RESTART", "HERSTART")
                                : i18n::pick("POWER OFF", "UIT");
    if (row == S_HR) {
        if (hr::pairing()) return "...";
        return hr::hasSaved() ? i18n::pick("FORGET", "VERGEET") : i18n::pick("PAIR", "KOPPEL");
    }
    if (row == S_REMOTE) {
        if (remote::pairing()) return "...";
        return remote::hasSaved() ? i18n::pick("FORGET", "VERGEET") : i18n::pick("PAIR", "KOPPEL");
    }
    if (row == S_THEME) return settings::get().dayTheme ? i18n::pick("LIGHT", "LICHT") : i18n::pick("DARK", "DONKER");
    return switchState(row) == 1 ? i18n::pick("ON", "AAN") : i18n::pick("OFF", "UIT");
}

void drawSettingsTabs() {
    char key[16];
    snprintf(key, sizeof(key), "tab%d", settingsTab);
    if (!changed(setTabCache, key)) return;
    M5Canvas& c = setTabC;
    c.fillSprite(th->bg);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextSize(1);
    c.setTextDatum(middle_center);
    int tw = W / SET_TAB_COUNT;
    for (int i = 0; i < SET_TAB_COUNT; i++) {
        bool on = i == settingsTab;
        c.fillRoundRect(i * tw + 8, 8, tw - 16, SET_TAB_H - 16, 14, on ? th->accent : th->btn);
        c.setTextColor(on ? th->bg : th->btnText);
        c.drawString(settingsTabName(i), i * tw + tw / 2, SET_TAB_H / 2);
        press::outline(c, i * tw + 8, 8, tw - 16, SET_TAB_H - 16, 14);
    }
    c.drawFastHLine(0, SET_TAB_H - 1, W, th->dim);
    fb::push(c, 0, BAR_H);
}

// One setting in a cell of the row: the whole width, or half of it when two settings share the row.
void drawSettingCell(M5Canvas& c, int r, int x0, int cw, int top) {
    char label[48], value[24];
    settingText(r, label, sizeof(label), value, sizeof(value));
    const int right = x0 + cw - 20;
    const int plusX = right - SET_ICON, minusX = plusX - 16 - SET_ICON;
    int mid = SET_ROW_H / 2, by = (SET_ROW_H - SET_ICON) / 2;
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextSize(1);
    c.setTextDatum(middle_left);
    c.setTextColor(th->fg);
    c.drawString(label, x0 + 24, mid);
    c.setTextDatum(middle_right);
    c.setTextColor(th->accent);
    auto iconButton = [&](int x, icons::Icon icon) {
        c.fillSmoothRoundRect(x, by, SET_ICON, SET_ICON, 16, th->btn);
        icons::draw(c, icon, x + SET_ICON / 2, by + SET_ICON / 2, 34, th->btnText, th->btn);
        press::outline(c, x, by, SET_ICON, SET_ICON, 16, top);
    };
    if (isNumeric(r)) {
        c.drawString(value, minusX - 24, mid);
        iconButton(minusX, icons::Icon::Minus);
        iconButton(plusX, icons::Icon::Plus);
    } else if (r == S_THEME) {
        bool day = settings::get().dayTheme;
        c.drawString(day ? i18n::pick("Light", "Licht") : i18n::pick("Dark", "Donker"), plusX - 24, mid);
        iconButton(plusX, day ? icons::Icon::Sun : icons::Icon::Moon);
    } else if (r == S_HR || r == S_GPS || r == S_REMOTE || r == S_OARS || r == S_LANG || isPowerRow(r)) {
        int bx = right - SET_TEXT_BTN_W;
        bool armed = isPowerRow(r) && powerArmed(r);
        c.drawString(value, bx - 24, mid);
        c.fillSmoothRoundRect(bx, by, SET_TEXT_BTN_W, SET_ICON, 16, armed ? th->warn : th->btn);
        c.setTextDatum(middle_center);
        c.setTextColor(armed ? th->bg : th->btnText);
        const char* btn = settingButton(r);
        if (c.textWidth(btn) > SET_TEXT_BTN_W - 20) c.setFont(&fonts::FreeSansBold12pt7b);
        c.drawString(btn, bx + SET_TEXT_BTN_W / 2, mid);
        press::outline(c, bx, by, SET_TEXT_BTN_W, SET_ICON, 16, top);
    } else {
        icons::drawSwitch(c, right - SET_SWITCH_W, (SET_ROW_H - SET_SWITCH_H) / 2, SET_SWITCH_W, SET_SWITCH_H,
                          switchState(r) == 1, th->accent, th->btn, th->bg);
        press::outline(c, right - SET_SWITCH_W, (SET_ROW_H - SET_SWITCH_H) / 2, SET_SWITCH_W, SET_SWITCH_H,
                       SET_SWITCH_H / 2, top);
    }
}

void drawSettingRow(int slot, int left, int rightRow) {
    char label[48], value[24], key[160];
    int pos = 0;
    for (int r : {left, rightRow}) {
        if (r < 0) {
            pos += snprintf(key + pos, sizeof(key) - pos, "-|");
            continue;
        }
        settingText(r, label, sizeof(label), value, sizeof(value));
        pos += snprintf(key + pos, sizeof(key) - pos, "%d|%s|%s|%s|", r, label, value, settingButton(r));
    }
    if (!changed(setRowCache[slot], key)) return;
    M5Canvas& c = setC;
    c.fillSprite(th->bg);
    int top = SET_TAB_H + slot * SET_ROW_H;
    if (left >= 0) {
        c.drawFastHLine(0, SET_ROW_H - 1, W, th->dim);
        if (rightRow >= 0) {
            drawSettingCell(c, left, 0, W / 2, top);
            drawSettingCell(c, rightRow, W / 2, W / 2, top);
            c.drawFastVLine(W / 2, 12, SET_ROW_H - 24, th->dim);
        } else {
            drawSettingCell(c, left, 0, W, top);
        }
    }
    fb::push(c, 0, BAR_H + top);
}
void enterWifiTab() {
    wifiScroll = 0;
    wifiEditing = false;
    net::cancelDisconnect();
    net::watchScan(true);
}

void leaveWifiTab() {
    wifiEditing = false;
    net::watchScan(false);
}

void drawWifiTabs(M5Canvas& c) {
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextSize(1);
    c.setTextDatum(middle_center);
    int tw = W / SET_TAB_COUNT;
    for (int i = 0; i < SET_TAB_COUNT; i++) {
        bool on = i == settingsTab;
        c.fillRoundRect(i * tw + 8, 8, tw - 16, SET_TAB_H - 16, 14, on ? th->accent : th->btn);
        c.setTextColor(on ? th->bg : th->btnText);
        c.drawString(settingsTabName(i), i * tw + tw / 2, SET_TAB_H / 2);
        press::outline(c, i * tw + 8, 8, tw - 16, SET_TAB_H - 16, 14);
    }
    c.drawFastHLine(0, SET_TAB_H - 1, W, th->dim);
}

void drawWifi() {
    if (wifiScroll > wifiMaxScroll()) wifiScroll = wifiMaxScroll();
    uint32_t passHash = 0;
    if (wifiEditing)
        for (const char* p = osk::text(); *p; ++p) passHash = passHash * 33 + (uint8_t)*p;
    char key[96];
    snprintf(key, sizeof(key), "%d|%lu|%d|%d|%d|%d|%s|%lu|%d", wifiEditing, (unsigned long)net::scanGeneration(),
             net::apCount(), wifiScroll, (int)net::state(), net::hasStoredNetwork() ? 1 : 0, net::ssid(),
             (unsigned long)passHash, net::scanning() ? 1 : 0);
    if (!changed(wifiCache, key)) return;

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    if (wifiEditing) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        char title[64];
        snprintf(title, sizeof(title), i18n::pick("Password for %s", "Wachtwoord voor %s"), wifiJoin);
        c.drawString(title, 24, 28);
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::draw(c, 48, pal, i18n::pick("JOIN", "VERBIND"));
        fb::push(c, 0, BAR_H);
        return;
    }

    if (startup::wifi()) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        c.drawString(i18n::pick("Choose a 2.4 GHz Wi-Fi network to sign in",
                                "Kies een 2.4 GHz Wi-Fi-netwerk om in te loggen"), 24, SET_TAB_H / 2);
        c.fillSmoothRoundRect(W - 210, 4, 190, SET_TAB_H - 8, 14, th->btn);
        press::outline(c, W - 210, 4, 190, SET_TAB_H - 8, 14);
        c.setTextColor(th->btnText);
        c.setTextDatum(middle_center);
        c.drawString(i18n::pick("Back", "Terug"), W - 115, SET_TAB_H / 2);
    } else drawWifiTabs(c);
    int y = SET_TAB_H;
    c.drawFastHLine(0, y + WIFI_HEAD - 1, W, th->dim);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextSize(1);
    c.setTextDatum(middle_left);
    c.setTextColor(th->fg);
    char savedBuf[64];
    const char* saved = i18n::pick("No network saved", "Geen netwerk opgeslagen");
    if (net::hasStoredNetwork()) {
        int sc = net::storedCount();
        if (sc > 1) {
            snprintf(savedBuf, sizeof(savedBuf), i18n::pick("%s (+%d saved)", "%s (+%d opgeslagen)"),
                     net::ssid()[0] ? net::ssid() : net::storedSsid(), sc - 1);
            saved = savedBuf;
        } else {
            saved = net::storedSsid();
        }
    }
    if (startup::wifi()) {
        if (net::state() == net::State::Connecting) saved = net::ssid();
        else if (net::state() == net::State::Failed)
            saved = i18n::pick("Can't connect. Check the password and try again.",
                               "Kan niet verbinden. Controleer het wachtwoord en probeer opnieuw.");
        else if (!net::hasStoredNetwork()) saved = i18n::pick("Tap your network below.", "Tik op je netwerk hieronder.");
    }
    c.drawString(saved, 24, y + WIFI_HEAD / 2);
    const char* status = i18n::pick("OFF", "UIT");
    uint16_t statusColor = th->label;
    switch (net::state()) {
        case net::State::Connected: status = i18n::pick("ON", "AAN"); statusColor = th->ok; break;
        case net::State::Connecting: status = i18n::pick("JOINING", "VERBINDEN"); statusColor = th->caution; break;
        case net::State::Failed: status = i18n::pick("FAILED", "MISLUKT"); statusColor = th->warn; break;
        case net::State::Off: break;
    }
    int bx = W - 20 - SET_TEXT_BTN_W;
    c.setTextDatum(middle_right);
    c.setTextColor(statusColor);
    if (startup::wifi()) {
        if (net::state() == net::State::Connecting)
            c.drawString(i18n::pick("Connecting...", "Verbinden..."), W - 24, y + WIFI_HEAD / 2);
    } else if (net::hasStoredNetwork()) {
        c.drawString(status, bx - 24, y + WIFI_HEAD / 2);
        c.fillSmoothRoundRect(bx, y + (WIFI_HEAD - SET_ICON) / 2, SET_TEXT_BTN_W, SET_ICON, 16, th->btn);
        c.setTextDatum(middle_center);
        c.setTextColor(th->btnText);
        c.drawString(i18n::pick("FORGET", "VERGEET"), bx + SET_TEXT_BTN_W / 2, y + WIFI_HEAD / 2);
        press::outline(c, bx, y + (WIFI_HEAD - SET_ICON) / 2, SET_TEXT_BTN_W, SET_ICON, 16);
    } else {
        c.drawString(status, W - 24, y + WIFI_HEAD / 2);
    }

    y += WIFI_HEAD;
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(middle_left);
    c.setTextColor(th->label);
    if (net::scanning() && net::apCount() == 0) c.drawString(i18n::pick("Scanning", "Scannen"), 24, y + WIFI_SUB / 2);
    else {
        char sub[32];
        snprintf(sub, sizeof(sub), i18n::pick("%d networks", "%d netwerken"), net::apCount());
        c.drawString(sub, 24, y + WIFI_SUB / 2);
    }
    int rx = W - 20 - 170;
    c.fillSmoothRoundRect(rx, y + (WIFI_SUB - 44) / 2, 170, 44, 12, th->btn);
    c.setTextDatum(middle_center);
    c.setTextColor(th->btnText);
    c.drawString(net::scanning() ? "SCAN..." : i18n::pick("RESCAN", "OPNIEUW"), rx + 85, y + WIFI_SUB / 2);
    press::outline(c, rx, y + (WIFI_SUB - 44) / 2, 170, 44, 12);

    int listTop = wifiListTop();
    int n = net::apCount();
    if (n == 0 && !net::scanning()) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("No networks found", "Geen netwerken gevonden"), 24, listTop + 36);
    }
    for (int i = 0; i < n; i++) {
        int ry = listTop + i * WIFI_ROW - wifiScroll;
        if (ry + WIFI_ROW <= listTop || ry >= c.height()) continue;
        const net::Ap* a = net::ap(i);
        if (!a) continue;
        c.setClipRect(0, listTop, W, c.height() - listTop);
        c.drawFastHLine(0, ry + WIFI_ROW - 1, W, th->dim);
        bool current = net::ssid()[0] && strcmp(a->ssid, net::ssid()) == 0 &&
                       (net::connected() || net::state() == net::State::Connecting);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(current ? th->accent : th->fg);
        c.drawString(a->ssid, 24, ry + WIFI_ROW / 2);
        char side[24];
        bool known = net::isStored(a->ssid);
        snprintf(side, sizeof(side), "%d   %s", a->rssi,
                 known ? i18n::pick("saved", "opgeslagen") : (a->open ? "open" : i18n::pick("lock", "slot")));
        c.setFont(&fonts::FreeSans12pt7b);
        c.setTextDatum(middle_right);
        c.setTextColor(th->label);
        c.drawString(side, W - 24, ry + WIFI_ROW / 2);
        if (press::touch.y >= listTop && net::state() != net::State::Connecting)
            press::outline(c, 4, ry, W - 8, WIFI_ROW, 12);
        c.clearClipRect();
    }
    fb::push(c, 0, BAR_H);
}

void onWifiTap(int x, int y) {
    int cy = y - BAR_H;
    if (cy < 0 || y >= BTN_Y) return;
    if (wifiEditing) {
        osk::Result r = osk::tap(x, cy, W, 48);
        if (r == osk::Result::Save) {
            net::connect(wifiJoin, osk::text(), Serial);
            wifiEditing = false;
        } else if (r == osk::Result::Cancel) {
            wifiEditing = false;
        }
        forceRedraw = true;
        return;
    }
    if (startup::wifi()) {
        if (cy < SET_TAB_H && x >= W - 210) startup::tap(x, cy);
        if (cy < SET_TAB_H + WIFI_HEAD || net::state() == net::State::Connecting) return;
    }
    if (cy >= SET_TAB_H && cy < SET_TAB_H + WIFI_HEAD) {
        int bx = W - 20 - SET_TEXT_BTN_W;
        if (net::hasStoredNetwork() && x >= bx) {
            net::forget();
            wifiScroll = 0;
            net::beginScan();
            forceRedraw = true;
        }
        return;
    }
    if (cy >= SET_TAB_H + WIFI_HEAD && cy < wifiListTop()) {
        if (x >= W - 20 - 170) {
            net::beginScan();
            forceRedraw = true;
        }
        return;
    }
    int rel = cy - wifiListTop() + wifiScroll;
    if (rel < 0) return;
    int i = rel / WIFI_ROW;
    const net::Ap* a = net::ap(i);
    if (!a) return;
    strlcpy(wifiJoin, a->ssid, sizeof(wifiJoin));
    bool saved = net::isStored(wifiJoin) &&
                 !(net::state() == net::State::Failed && strcmp(wifiJoin, net::ssid()) == 0);
    if (a->open || saved) net::connect(wifiJoin, saved ? nullptr : "", Serial);
    else {
        osk::start("", 63, osk::Kind::Secret);
        wifiEditing = true;
    }
    forceRedraw = true;
}

// Strava is a detail page of the signed-in account. Only show a one-time link
// requested on this visit, never one left in the worker's cache on re-entry.
enum class StravaPage { Closed, Details, Qr, Confirm };
StravaPage stravaPage = StravaPage::Closed;
bool stravaNeedsStatus = false;
uint32_t stravaDrawnGeneration = 0;

struct StravaButton {
    int x, y, w;

    bool hit(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + SET_ICON;
    }

    void draw(M5Canvas& c, i18n::Id label, bool enabled, bool primary = false, bool danger = false) const {
        const char* text = i18n::tr(label);
        uint16_t bg = !enabled ? th->dim : danger ? th->warn : primary ? th->accent : th->btn;
        c.fillSmoothRoundRect(x, y, w, SET_ICON, 16, bg);
        c.setFont(&fonts::FreeSansBold18pt7b);
        if (c.textWidth(text) > w - 24) c.setFont(&fonts::FreeSansBold12pt7b);
        if (c.textWidth(text) > w - 16) c.setFont(&fonts::FreeSansBold9pt7b);
        c.setTextColor(enabled && danger ? TFT_WHITE : enabled && primary ? th->bg : th->btnText);
        c.setTextDatum(middle_center);
        c.drawString(text, x + w / 2, y + SET_ICON / 2);
        if (enabled) press::outline(c, x, y, w, SET_ICON, 16);
    }
};

constexpr int STRAVA_Y = CONTENT_H - SET_ICON - 20;
constexpr StravaButton STRAVA_CHECK{W - 324, SET_TAB_H + 8, 300};
constexpr StravaButton STRAVA_MAIN{24, STRAVA_Y, W - 624};
constexpr StravaButton STRAVA_RETRY{W - 584, STRAVA_Y, 264};
constexpr StravaButton STRAVA_DISCONNECT{W - 304, STRAVA_Y, 280};
constexpr StravaButton STRAVA_NEW_QR{408, STRAVA_Y, 400};

void drawStrava() {
    // A background upload may already own the worker when the page opens.
    if (stravaNeedsStatus && !cloud::busy()) {
        stravaNeedsStatus = false;
        cloud::stravaAction("status");
    }
    uint32_t generation = cloud::generation();
    bool busy = cloud::busy();
    char key[48];
    snprintf(key, sizeof(key), "strava|%d|%lu|%d", (int)stravaPage, (unsigned long)generation, busy);
    if (!changed(acctCache, key)) return;
    stravaDrawnGeneration = generation;
    const auto info = cloud::stravaInfo();
    if ((stravaPage == StravaPage::Qr && info.linked) ||
        (stravaPage == StravaPage::Confirm && !info.linked)) stravaPage = StravaPage::Details;
    bool qr = stravaPage == StravaPage::Qr && info.url[0];
    bool confirm = stravaPage == StravaPage::Confirm;

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    drawWifiTabs(c);
    c.setTextDatum(middle_left);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(th->fg);
    c.drawString("Strava", 24, SET_TAB_H + SET_ROW_H / 2);
    char line[128];
    snprintf(line, sizeof(line), i18n::tr(i18n::StravaPending), info.pending);
    c.setTextColor(info.pending ? th->accent : th->label);
    c.drawString(line, W / 3, SET_TAB_H + SET_ROW_H / 2);
    STRAVA_CHECK.draw(c, i18n::StravaCheck, !busy && !confirm);
    c.drawFastHLine(0, SET_TAB_H + SET_ROW_H - 1, W, th->dim);
    if (qr) {
        // A 255-byte URL fits version 10. Leave a white quiet zone on both themes.
        c.fillRect(24, 182, 360, 360, TFT_WHITE);
        c.qrcode(info.url, 54, 212, 300, 10);
    }

    int left = qr ? STRAVA_NEW_QR.x : 24;
    int width = W - left - 24;
    auto text = [&](int y, const char* value, uint16_t color, bool large = false) {
        c.setFont(large ? &fonts::FreeSansBold18pt7b : &fonts::FreeSansBold12pt7b);
        if (large && c.textWidth(value) > width) c.setFont(&fonts::FreeSansBold12pt7b);
        if (c.textWidth(value) > width) c.setFont(&fonts::FreeSansBold9pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(color);
        c.setClipRect(left, y - 22, width, 44);
        c.drawString(value, left, y);
        c.clearClipRect();
    };
    if (info.linked) {
        snprintf(line, sizeof(line), i18n::tr(i18n::StravaAthlete), info.athlete[0] ? info.athlete : "-");
        text(202, line, th->fg, true);
        text(244, i18n::tr(info.enabled ? i18n::StravaActive : i18n::StravaVerify), info.enabled ? th->ok : th->accent);
    } else {
        text(202, i18n::tr(qr ? i18n::StravaScan : i18n::StravaNewSessions), th->fg, true);
        text(244, i18n::tr(qr ? i18n::StravaApprove : i18n::StravaPhone), th->label);
    }
    text(290, i18n::tr(i18n::StravaPrivate), th->fg);
    text(324, i18n::tr(i18n::StravaVisibility), th->fg);
    if (info.message[0]) text(372, info.message, th->label);
    bool error = false;
    cloud::status(line, sizeof(line), error);
    int number = cloud::uploadingNumber();
    if (number >= 0 && !error)
        snprintf(line, sizeof(line), i18n::tr(i18n::StravaUploading), number, cloud::progressPct());
    else if (busy && !line[0]) strlcpy(line, i18n::tr(i18n::StravaWorking), sizeof(line));
    if (line[0]) text(416, line, error ? th->warn : busy ? th->accent : th->ok);

    if (confirm) {
        STRAVA_MAIN.draw(c, i18n::StravaConfirm, !busy, false, true);
        STRAVA_DISCONNECT.draw(c, i18n::StravaCancel, true);
    } else if (info.linked) {
        STRAVA_MAIN.draw(c, info.enabled ? i18n::StravaPause : i18n::StravaEnable,
                         !busy && (info.enabled || info.athlete[0]), true);
        STRAVA_RETRY.draw(c, i18n::StravaRetry, !busy);
        STRAVA_DISCONNECT.draw(c, i18n::StravaDisconnect, !busy);
    } else if (qr) STRAVA_NEW_QR.draw(c, i18n::StravaNewCode, !busy);
    else STRAVA_MAIN.draw(c, i18n::StravaConnect, !busy, true);
    fb::push(c, 0, BAR_H);
}

void onStravaTap(int x, int cy) {
    if (stravaPage == StravaPage::Confirm && STRAVA_DISCONNECT.hit(x, cy)) {
        stravaPage = StravaPage::Details;
        return;
    }
    // Don't reinterpret a tap as a different action if a worker finished between frames.
    const auto info = cloud::stravaInfo();
    if (cloud::busy() || cloud::generation() != stravaDrawnGeneration || !cloud::isSignedIn()) return;
    if (stravaPage == StravaPage::Confirm) {
        if (STRAVA_MAIN.hit(x, cy) && info.linked) cloud::stravaAction("disconnect");
        stravaPage = StravaPage::Details;
    } else if (STRAVA_CHECK.hit(x, cy)) {
        cloud::stravaAction("status");
    } else if (info.linked) {
        if (STRAVA_DISCONNECT.hit(x, cy)) stravaPage = StravaPage::Confirm;
        else if (STRAVA_RETRY.hit(x, cy)) cloud::stravaAction("retry");
        else if (STRAVA_MAIN.hit(x, cy) && (info.enabled || info.athlete[0]))
            cloud::stravaAction(info.enabled ? "pause" : "enable");
    } else {
        bool qr = stravaPage == StravaPage::Qr && info.url[0];
        if ((qr ? STRAVA_NEW_QR : STRAVA_MAIN).hit(x, cy) && cloud::stravaAction("start"))
            stravaPage = StravaPage::Qr;
    }
}

void drawAccount() {
    if (stravaPage != StravaPage::Closed) {
        if (cloud::isSignedIn()) return drawStrava();
        stravaPage = StravaPage::Closed;
    }
    if (!acctEmail[0]) cloud::email(acctEmail, sizeof(acctEmail));
    uint32_t textHash = 0;
    if (acctEdit != AcctEdit::None)
        for (const char* p = osk::text(); *p; ++p) textHash = textHash * 33 + (uint8_t)*p;
    char key[128];
    snprintf(key, sizeof(key), "%d|%lu|%d|%s|%s|%lu", (int)acctEdit, (unsigned long)cloud::generation(),
             cloud::busy() ? 1 : 0, acctEmail, acctCode, (unsigned long)textHash);
    if (!changed(acctCache, key)) return;

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    if (acctEdit != AcctEdit::None) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        const char* title = acctEdit == AcctEdit::Email ? i18n::pick("Account e-mail", "E-mailadres")
                            : acctEdit == AcctEdit::Code ? i18n::pick("6-digit login code", "6-cijferige inlogcode")
                            : acctEdit == AcctEdit::Owner ? i18n::pick("OpenRowCoach welcome name", "Welkomstnaam voor OpenRowCoach")
                                                         : i18n::pick("Analysis server URL", "Analyseserver URL");
        c.drawString(title, 24, 28);
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::draw(c, 48, pal);
        fb::push(c, 0, BAR_H);
        return;
    }

    drawWifiTabs(c);
    int y = SET_TAB_H;
    int bx = W - 20 - 220;
    bool signedIn = cloud::isSignedIn();
    bool busy = cloud::busy();

    auto drawBtn = [&](int ry, const char* label, bool accent, bool navigation = false) {
        bool disabled = busy && !navigation;
        uint16_t bg = disabled ? th->dim : (accent ? th->accent : th->btn);
        c.fillSmoothRoundRect(bx, ry + (SET_ROW_H - SET_ICON) / 2, 220, SET_ICON, 16, bg);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_center);
        c.setTextColor(accent && !disabled ? th->bg : th->btnText);
        c.drawString(label, bx + 110, ry + SET_ROW_H / 2);
        if (!disabled) press::outline(c, bx, ry + (SET_ROW_H - SET_ICON) / 2, 220, SET_ICON, 16);
    };

    char url[96];
    cloud::serverUrl(url, sizeof(url));

    if (signedIn) {
        char em[96];
        cloud::email(em, sizeof(em));
        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("SIGNED IN AS", "INGELOGD ALS"), 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(th->ok);
        c.drawString(em[0] ? em : "(account)", 24, y + 60);
        drawBtn(y, i18n::pick("SIGN OUT", "UITLOGGEN"), false);
        y += SET_ROW_H;

        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString("SERVER", 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(th->fg);
        c.drawString(url, 24, y + 60);
        drawBtn(y, i18n::pick("EDIT URL", "WIJZIG URL"), false);
        y += SET_ROW_H;

        char owner[cloud::OWNER_MAX + 1];
        cloud::ownerName(owner, sizeof(owner));
        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("OpenRowCoach welcome name", "WELKOMSTNAAM VOOR OPENROWCOACH"), 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        if (c.textWidth(owner) > bx - 48) c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(th->fg);
        c.drawString(owner[0] ? owner : i18n::pick("Tap to add your name", "Tik om je naam toe te voegen"), 24, y + 60);
        drawBtn(y, i18n::pick("EDIT NAME", "WIJZIG NAAM"), false);
        y += SET_ROW_H;

        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        c.drawString("Strava", 24, y + 28);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(th->label);
        c.drawString(i18n::tr(i18n::StravaNewSessions), 24, y + 64);
        drawBtn(y, i18n::tr(i18n::StravaOpen), false, true);
        y += SET_ROW_H;
    } else {
        // Row 0: Email + Send code
        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("E-MAIL (tap to edit)", "E-MAIL (tik om te wijzigen)"), 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(acctEmail[0] ? th->fg : th->label);
        c.drawString(acctEmail[0] ? acctEmail : i18n::pick("tap to enter e-mail", "tik om e-mail in te voeren"), 24, y + 60);
        drawBtn(y, i18n::pick("SEND CODE", "STUUR CODE"), acctEmail[0] != '\0');
        y += SET_ROW_H;

        // Row 1: 6-digit code + Sign in
        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("LOGIN CODE (tap to edit)", "INLOGCODE (tik om te wijzigen)"), 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(acctCode[0] ? th->fg : th->label);
        c.drawString(acctCode[0] ? acctCode : i18n::pick("6-digit code from e-mail", "6-cijferige code uit e-mail"), 24, y + 60);
        drawBtn(y, i18n::pick("SIGN IN", "INLOGGEN"), acctEmail[0] != '\0' && acctCode[0] != '\0');
        y += SET_ROW_H;

        // Row 2: Server URL
        c.drawFastHLine(0, y + SET_ROW_H - 1, W, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString("SERVER", 24, y + 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(th->fg);
        c.drawString(url, 24, y + 60);
        drawBtn(y, i18n::pick("EDIT URL", "WIJZIG URL"), false);
        y += SET_ROW_H;
    }

    // Status message
    char msg[96];
    bool isErr = false;
    cloud::status(msg, sizeof(msg), isErr);
    if (msg[0]) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(isErr ? th->warn : th->ok);
        c.drawString(msg, 24, y + 44);
    }

    fb::push(c, 0, BAR_H);
}

void onAccountTap(int x, int y) {
    int cy = y - BAR_H;
    if (acctEdit != AcctEdit::None) {
        osk::Result r = osk::tap(x, cy, W, 48);
        if (r == osk::Result::Save) {
            if (acctEdit == AcctEdit::Email) strlcpy(acctEmail, osk::text(), sizeof(acctEmail));
            else if (acctEdit == AcctEdit::Code) strlcpy(acctCode, osk::text(), sizeof(acctCode));
            else if (acctEdit == AcctEdit::Url) cloud::setServerUrl(osk::text());
            else if (acctEdit == AcctEdit::Owner && !cloud::setOwnerName(osk::text())) {
                showHint(i18n::pick("Enter a name to save", "Voer een naam in om op te slaan"));
                return;
            }
            acctEdit = AcctEdit::None;
        } else if (r == osk::Result::Cancel) {
            acctEdit = AcctEdit::None;
        }
        forceRedraw = true;
        return;
    }

    if (cy < SET_TAB_H) return;
    if (stravaPage != StravaPage::Closed) return onStravaTap(x, cy);
    int row = (cy - SET_TAB_H) / SET_ROW_H;
    if (row == 3 && cloud::isSignedIn()) {
        stravaPage = StravaPage::Details;
        stravaNeedsStatus = true;
        forceRedraw = true;
        return;
    }
    if (cloud::busy()) return;
    int bx = W - 20 - 220;
    bool onBtn = x >= bx;

    if (cloud::isSignedIn()) {
        if (row == 0 && onBtn) {
            cloud::logout();
            acctCode[0] = '\0';
        } else if (row == 1) {
            char url[96];
            cloud::serverUrl(url, sizeof(url));
            osk::start(url, sizeof(url) - 1, osk::Kind::Plain);
            acctEdit = AcctEdit::Url;
        } else if (row == 2) {
            char owner[cloud::OWNER_MAX + 1];
            cloud::ownerName(owner, sizeof(owner));
            osk::start(owner, cloud::OWNER_MAX);
            acctEdit = AcctEdit::Owner;
        }
    } else {
        if (row == 0) {
            if (onBtn && acctEmail[0]) {
                cloud::requestCode(acctEmail);
            } else if (!onBtn) {
                osk::start(acctEmail, sizeof(acctEmail) - 1, osk::Kind::Email);
                acctEdit = AcctEdit::Email;
            }
        } else if (row == 1) {
            if (onBtn && acctEmail[0] && acctCode[0]) {
                cloud::verifyCode(acctEmail, acctCode);
            } else if (!onBtn) {
                osk::start(acctCode, 6, osk::Kind::Code);
                acctEdit = AcctEdit::Code;
            }
        } else if (row == 2) {
            char url[96];
            cloud::serverUrl(url, sizeof(url));
            osk::start(url, sizeof(url) - 1, osk::Kind::Plain);
            acctEdit = AcctEdit::Url;
        }
    }
    forceRedraw = true;
}

// Firmware row on the System tab sits in slot 1 (right below Restart / Power off) with a button on the right.
constexpr int FW_BTN_W = 220, FW_BTN_X = W - 20 - FW_BTN_W;
int fwRowTop() { return BAR_H + SET_TAB_H + SET_ROW_H; }

void drawRecovery(bool busy) {
    bool previous = ota::hasPrevious();
    bool reinstall = pending.armed(Action::Reinstall, millis());
    bool rollback = pending.armed(Action::Rollback, millis());
    char key[32];
    snprintf(key, sizeof(key), "recovery%d%d%d%d", busy, previous, reinstall, rollback);
    if (!changed(setRowCache[2], key)) return;
    setC.fillSprite(th->bg);
    setC.setTextSize(1);
    setC.setTextDatum(middle_center);
    auto button = [&](int x, const char* text, bool enabled, bool armed) {
        constexpr int width = W / 2 - 32;
        uint16_t bg = !enabled ? th->dim : armed ? th->warn : th->btn;
        setC.fillSmoothRoundRect(x, 8, width, SET_ICON, 16, bg);
        setC.setFont(&fonts::FreeSansBold18pt7b);
        if (setC.textWidth(text) > width - 28) setC.setFont(&fonts::FreeSansBold12pt7b);
        setC.setTextColor(!enabled ? th->label : armed ? TFT_WHITE : th->btnText);
        setC.drawString(text, x + width / 2, SET_ROW_H / 2);
        if (enabled) press::outline(setC, x, 8, width, SET_ICON, 16);
    };
    button(20, reinstall ? i18n::pick("Confirm reinstall", "Opnieuw installeren bevestigen")
                         : i18n::pick("Reinstall current", "Huidige opnieuw installeren"), !busy, reinstall);
    button(W / 2 + 12, !previous ? i18n::pick("No previous firmware", "Geen vorige firmware")
                       : rollback ? i18n::pick("Confirm rollback", "Terugzetten bevestigen")
                                  : i18n::pick("Roll back to previous", "Vorige terugzetten"), previous && !busy, rollback);
    fb::push(setC, 0, fwRowTop() + SET_ROW_H);
}

void drawSettings() {
    if (settingsTab == TAB_WIFI) {
        drawWifi();
        return;
    }
    if (settingsTab == TAB_ACCOUNT) {
        drawAccount();
        return;
    }
    drawSettingsTabs();
    if (settingsTab != TAB_SYSTEM) {
        for (int i = 0; i < SET_ROWS; i++)
            drawSettingRow(i, SET_TABS[settingsTab].rows[i][0], SET_TABS[settingsTab].rows[i][1]);
        return;
    }

    // Slot 0: Restart | Power off
    drawSettingRow(0, SET_TABS[TAB_SYSTEM].rows[0][0], SET_TABS[TAB_SYSTEM].rows[0][1]);

    // Slot 1: Firmware version + status on the left, CHECK / UPDATE button on the right.
#ifndef FW_BUILD
#define FW_BUILD "unknown"
#endif
    char fwLine[112], fwBtn[24];
    uint16_t fwCol = th->fg;
    bool otaBusy = ota::busy();
    bool otaAvail = ota::updateAvailable();
    char status[96];
    bool error = false;
    ota::status(status, sizeof(status), error);
    if (ota::installing()) {
        strlcpy(fwLine, status, sizeof(fwLine));
        snprintf(fwBtn, sizeof(fwBtn), "%d%%", ota::progressPct());
        fwCol = th->accent;
    } else if (otaBusy) {
        snprintf(fwLine, sizeof(fwLine), "%s", status);
        snprintf(fwBtn, sizeof(fwBtn), "%s", i18n::pick("CHECKING", "ZOEKEN"));
        fwCol = th->label;
    } else if (pending.armed(Action::Reinstall, millis()) || pending.armed(Action::Rollback, millis())) {
        const char* prompt = pending.armed(Action::Reinstall, millis())
            ? i18n::pick("Reinstall v%s? This overwrites the previous slot.", "v%s opnieuw installeren? Vorige versie wordt gewist.")
            : i18n::pick("Leave v%s and restart with the previous firmware?", "v%s verlaten en herstarten met de vorige firmware?");
        snprintf(fwLine, sizeof(fwLine), prompt, ota::currentVersion());
        strlcpy(fwBtn, otaAvail ? "UPDATE" : i18n::pick("CHECK", "CONTROLEER"), sizeof(fwBtn));
        fwCol = th->warn;
    } else if (error) {
        snprintf(fwLine, sizeof(fwLine), "v%s: %s", ota::currentVersion(), status);
        strlcpy(fwBtn, otaAvail ? i18n::pick("RETRY", "OPNIEUW") : i18n::pick("CHECK", "CONTROLEER"), sizeof(fwBtn));
        fwCol = th->warn;
    } else if (otaAvail) {
        char ver[24];
        ota::availableVersion(ver, sizeof(ver));
        snprintf(fwLine, sizeof(fwLine), i18n::pick("v%s   ->   v%s available", "v%s   ->   v%s beschikbaar"),
                 ota::currentVersion(), ver);
        snprintf(fwBtn, sizeof(fwBtn), "UPDATE");
        fwCol = th->accent;
    } else {
        if (status[0]) {
            snprintf(fwLine, sizeof(fwLine), "v%s (%s)   -   %s", ota::currentVersion(), FW_BUILD, status);
            fwCol = th->ok;
        } else {
            snprintf(fwLine, sizeof(fwLine), "v%s (%s)", ota::currentVersion(), FW_BUILD);
            fwCol = th->fg;
        }
        snprintf(fwBtn, sizeof(fwBtn), "%s", i18n::pick("CHECK", "CONTROLEER"));
    }
    char fwKey[160];
    snprintf(fwKey, sizeof(fwKey), "fw|%s|%s|%d|%d", fwLine, fwBtn, (int)otaBusy, (int)otaAvail);
    if (changed(setRowCache[1], fwKey)) {
        M5Canvas& c = setC;
        c.fillSprite(th->bg);
        c.drawFastHLine(0, SET_ROW_H - 1, W, th->dim);
        c.setTextSize(1);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString("FIRMWARE", 24, 26);
        c.setFont(&fonts::FreeSansBold18pt7b);
        if (c.textWidth(fwLine) > FW_BTN_X - 48) c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(fwCol);
        c.setClipRect(20, 40, FW_BTN_X - 40, SET_ROW_H - 41);
        c.drawString(fwLine, 24, 60);
        c.clearClipRect();

        int by = (SET_ROW_H - SET_ICON) / 2;
        uint16_t bg = otaBusy ? th->dim : (otaAvail ? th->accent : th->btn);
        c.fillSmoothRoundRect(FW_BTN_X, by, FW_BTN_W, SET_ICON, 16, bg);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_center);
        c.setTextColor(otaAvail && !otaBusy ? th->bg : th->btnText);
        c.drawString(fwBtn, FW_BTN_X + FW_BTN_W / 2, SET_ROW_H / 2);
        if (!otaBusy) press::outline(c, FW_BTN_X, by, FW_BTN_W, SET_ICON, 16);
        fb::push(c, 0, fwRowTop());
    }

    drawRecovery(otaBusy);
    sysinfo::Info si = sysinfo::get();
    int y = fwRowTop() + 2 * SET_ROW_H + 8;

    char cpu[64];
    uint16_t cpuColor = th->fg;
    if (si.cpuPct[0] < 0) {
        snprintf(cpu, sizeof(cpu), "%s", i18n::pick("measuring...", "meten..."));
    } else {
        snprintf(cpu, sizeof(cpu), "core 0  %.0f%%     core 1  %.0f%%     %d MHz", si.cpuPct[0], si.cpuPct[1],
                 si.cpuMhz);
        if (fmaxf(si.cpuPct[0], si.cpuPct[1]) >= 90) cpuColor = th->caution;
    }
    drawRow(8, y, "CPU", cpu, cpuColor, true);

    char mem[112];
    snprintf(mem, sizeof(mem), i18n::pick("RAM %lu KB free (min %lu)     PSRAM %.1f / %.1f MB",
                                          "RAM %lu KB vrij (min %lu)     PSRAM %.1f / %.1f MB"),
             (unsigned long)(si.heapFree / 1024), (unsigned long)(si.heapLowest / 1024),
             si.psramFree / 1048576.0f, si.psramTotal / 1048576.0f);
    drawRow(9, y + ROW_H, i18n::pick("Memory", "Geheugen"), mem, th->fg, true);

    bool sd = logger::sdReady();
    char sdLine[48];
    snprintf(sdLine, sizeof(sdLine), i18n::pick("%s     log drops: %lu", "%s     gemiste metingen: %lu"),
             sd ? "OK" : i18n::pick("not found", "niet gevonden"),
             (unsigned long)logger::dropped());
    char upLine[96], up[24];
    uint32_t h = si.uptimeS / 3600, m = si.uptimeS / 60 % 60;
    if (h) snprintf(up, sizeof(up), "%lu h %02lu min", (unsigned long)h, (unsigned long)m);
    else snprintf(up, sizeof(up), "%lu min %02lu s", (unsigned long)m, (unsigned long)(si.uptimeS % 60));
    snprintf(upLine, sizeof(upLine),
#if SIM_MODE
             "SIM     %s     start: %s",
#else
             "%s     start: %s",
#endif
             up, sysinfo::resetReason());
    char storage[74], uptime[112];
    snprintf(storage, sizeof(storage), "SD: %s", sdLine);
    snprintf(uptime, sizeof(uptime), "%s: %s", i18n::pick("Uptime", "Aan sinds"), upLine);
    drawRow(10, y + 2 * ROW_H, storage, uptime, sd ? th->fg : th->warn, true);
}

// A full-screen note, then the device goes down. A running session is stopped first and its files closed on the
// card, so nothing recorded so far is lost.
void shutdownDevice(bool powerOff) {
    if (metrics::view().state == metrics::State::Running) metrics::stop();
    bool saved = logger::flushAll(3000);
    if (!saved) Serial.println("[system] the log was not flushed in time");

    M5.Display.fillRect(0, BAR_H, W, H - BAR_H, th->bg);
    M5.Display.setFont(&fonts::FreeSansBold24pt7b);
    M5.Display.setTextSize(1);
    M5.Display.setTextDatum(middle_center);
    M5.Display.setTextColor(th->fg, th->bg);
    M5.Display.drawString(powerOff ? i18n::pick("Powering off...", "Uitschakelen...") : i18n::pick("Restarting...", "Opnieuw starten..."), W / 2, H / 2);
    Serial.printf("[system] %s\n", powerOff ? "power off" : "restart");
    Serial.flush();
    delay(600);

    if (!powerOff) ESP.restart();
    // Sleeps the display, pulses the power-off line, and falls back to deep sleep when something else (USB) is still
    // supplying power. The I2C lock is taken for good: nothing else may use the bus meanwhile.
    board::I2CLock lock;
    M5.Power.powerOff();
}

void applySettings(bool full);
void cycleLang();
void openGps();
void openOarSeats();

void onSettingsTap(int x, int y, const TapConfirm& previous) {
    if (settingsTab == TAB_WIFI && wifiEditing) {
        onWifiTap(x, y);
        return;
    }
    if (settingsTab == TAB_ACCOUNT && acctEdit != AcctEdit::None) {
        onAccountTap(x, y);
        return;
    }
    if (y >= BAR_H && y < BAR_H + SET_TAB_H) {
        int tab = min(SET_TAB_COUNT - 1, x / (W / SET_TAB_COUNT));
        stravaPage = StravaPage::Closed;
        if (tab != settingsTab) {
            if (settingsTab == TAB_WIFI) {
                leaveWifiTab();
                net::disconnect();
            }
            settingsTab = tab;
            if (settingsTab == TAB_WIFI) enterWifiTab();
            M5.Display.fillRect(0, BAR_H, W, BTN_Y - BAR_H, th->bg);
            forceRedraw = true;
        }
        return;
    }
    if (settingsTab == TAB_WIFI) {
        onWifiTap(x, y);
        return;
    }
    if (settingsTab == TAB_ACCOUNT) {
        onAccountTap(x, y);
        return;
    }
    if (settingsTab == TAB_SYSTEM) {
        int fwY = fwRowTop();
        if (y >= fwY) {
            if (y < fwY + SET_ROW_H && x >= FW_BTN_X - 16) {
                if (ota::busy()) return;
                if (!net::connected() && !net::hasStoredNetwork()) {
                    showHint(i18n::pick("Set up Wi-Fi under Settings -> WI-FI first", "Stel eerst Wi-Fi in onder Instellingen -> WI-FI"));
                } else if (ota::updateAvailable()) {
                    if (metrics::view().state == metrics::State::Running) {
                        showHint(i18n::pick("Stop recording before updating", "Stop de opname voor de update"));
                    } else {
                        ota_notes_ui::offer();
                    }
                } else {
                    ota::check();
                }
                forceRedraw = true;
            } else if (y >= fwY + SET_ROW_H + 8 && y < fwY + 2 * SET_ROW_H - 8 && !ota::busy()) {
                if (x >= 20 && x < W / 2 - 12) {
                    if (pending.confirm(previous, Action::Reinstall, millis())) ota::reinstall();
                } else if (x >= W / 2 + 12 && x < W - 20 && ota::hasPrevious()) {
                    if (pending.confirm(previous, Action::Rollback, millis())) ota::rollback();
                }
                forceRedraw = true;
            }
            return;
        }
        // Above the Firmware row is slot 0 (Restart | Power off); fall through to the normal row handler.
    }
    int slot = (y - BAR_H - SET_TAB_H) / SET_ROW_H;
    if (y < BAR_H + SET_TAB_H || slot >= SET_ROWS) return;
    const int (&pair)[2] = SET_TABS[settingsTab].rows[slot];
    int cell = pair[1] >= 0 && x >= W / 2 ? 1 : 0;  // two settings share the row, one in each half
    int row = pair[cell];
    if (row < 0) return;
    int cx0 = pair[1] >= 0 ? cell * (W / 2) : 0, cw = pair[1] >= 0 ? W / 2 : W;
    int plusX = cx0 + cw - 20 - SET_ICON, minusX = plusX - 16 - SET_ICON;
    bool minus = x >= minusX - 8 && x < minusX + SET_ICON + 8;
    bool plus = x >= plusX - 8;
    bool toggle = x >= cx0 + cw / 2;  // the whole right half of the cell of a switch
    Settings& s = settings::get();
    bool full = false;
    switch (row) {
        case S_AUTO: if (toggle) s.autoThreshold = !s.autoThreshold; break;
        case S_K:
            if (s.autoThreshold) return;  // the setting is not in use
            if (minus) s.thresholdK = fmaxf(1.0f, s.thresholdK - 0.1f);
            if (plus) s.thresholdK = fminf(3.5f, s.thresholdK + 0.1f);
            break;
        case S_FLOOR:
            if (s.autoThreshold) return;
            if (minus) s.thresholdFloorG = fmaxf(0.04f, s.thresholdFloorG - 0.01f);
            if (plus) s.thresholdFloorG = fminf(0.40f, s.thresholdFloorG + 0.01f);
            break;
        case S_RATIO:
            if (minus) s.ratioShift = fmaxf(-0.8f, roundf((s.ratioShift - 0.1f) * 10) / 10);
            if (plus) s.ratioShift = fminf(0.8f, roundf((s.ratioShift + 0.1f) * 10) / 10);
            break;
        case S_BRIGHT:
            if (minus) s.brightness = (uint8_t)max(20, s.brightness - 25);
            if (plus) s.brightness = (uint8_t)min(255, s.brightness + 25);
            break;
        case S_RAW: if (toggle) s.rawLog = !s.rawLog; break;
        case S_FUSION: if (toggle) s.fusion = !s.fusion; break;
        case S_CAM_MIRROR: if (toggle) s.camMirror = !s.camMirror; break;
        case S_THEME: if (toggle) { s.dayTheme = !s.dayTheme; full = true; } break;
        case S_FLIP: if (toggle) { s.flip = !s.flip; full = true; } break;
        case S_HR:
            if (toggle && !hr::pairing()) {
                if (hr::hasSaved()) hr::forget();
                else hr::startPairing();
            }
            return;
        case S_REMOTE:
            if (toggle && !remote::pairing()) {
                if (remote::hasSaved()) remote::forget();
                else remote::startPairing();
            }
            return;
        case S_LANG:
            if (toggle) cycleLang();  // saves and redraws itself
            return;
        case S_RESTART:
        case S_POWEROFF:
            if (toggle && pending.confirm(previous, powerAction(row), millis())) shutdownDevice(row == S_POWEROFF);
            return;
        case S_GPS:
            openGps();
            return;
        case S_OARS:
            if (toggle) openOarSeats();
            return;
    }
    if (minus || plus || toggle) {
        settings::save();
        applySettings(full);
    }
}

// ---- camera & map content --------------------------------------------------

void clearScreen();

PipMode pipMode() { return (PipMode)settings::get().pipMode; }

bool cameraVisible() { return !startup::active() && screen == Screen::Home && pipMode() == PipCamera; }
bool mapOnMain() { return screen == Screen::Home && pipMode() == PipMap; }

// Rectangle of the Main-screen corner content (camera or PIP map).
void contentRect(int& x, int& y, int& w, int& h) {
    if (settings::get().camFull) {
        x = 0, y = FULL_CAM_Y, w = W, h = FULL_CAM_H;
    } else {
        x = 0, y = BAR_H, w = PIP_W, h = PIP_H;
    }
}

bool inContentRect(int px, int py) {
    if (!(cameraVisible() || mapOnMain())) return false;
    int x, y, w, h;
    contentRect(x, y, w, h);
    return px >= x && px < x + w && py >= y && py < y + h;
}

void updateCamera() {
    camera::setActive(cameraVisible());
    camShown = camera::Status::Off;
}

void drawCamera() {
    if (!cameraVisible()) return;
    int x, y, w, h;
    contentRect(x, y, w, h);
    camera::Status st = camera::status();
    if (st != camera::Status::Running && (st != camShown || forceRedraw)) {
        M5.Display.fillRect(x, y, w, h, TFT_BLACK);
        M5.Display.setFont(&fonts::FreeSansBold18pt7b);
        M5.Display.setTextSize(1);
        M5.Display.setTextDatum(middle_center);
        M5.Display.setTextColor(st == camera::Status::Failed ? TFT_RED : TFT_WHITE, TFT_BLACK);
        M5.Display.drawString(st == camera::Status::Failed
                                  ? i18n::pick("Camera not available", "Camera niet beschikbaar")
                                  : i18n::pick("Camera starting...", "Camera starten..."),
                              x + w / 2, y + h / 2);
    }
    camShown = st;
    const Settings& s = settings::get();
    // The sensor is fixed to the case, so a flipped display needs a flipped image.
    camera::draw(x, y, w, h, s.camMirror, s.flip != cfg::CAM_ROTATE_180);
}

// The map canvas and its screen position for the current layout, or nullptr.
M5Canvas* mapCanvasFor(int& sx, int& sy, bool& full) {
    if (screen == Screen::Map) {
        sx = 0, sy = FULL_CAM_Y, full = true;
        return &mapC;
    }
    if (mapOnMain()) {
        if (settings::get().camFull) {
            sx = 0, sy = FULL_CAM_Y, full = true;
            return &mapC;
        }
        sx = 0, sy = BAR_H, full = false;
        return &mapPipC;
    }
    return nullptr;
}

bool mapFullShown() { return screen == Screen::Map || (mapOnMain() && settings::get().camFull); }

// A full map frame takes longer than a UI frame, so it is drawn by its own task on the other
// core and only pushed from here; the timer and metrics keep updating meanwhile.
enum class MapJob : uint8_t { Idle, Drawing, Done };
std::atomic<MapJob> mapJob{MapJob::Idle};
TaskHandle_t mapTask = nullptr;
M5Canvas* mapJobCanvas = nullptr;
mapview::View mapJobView;
uint32_t mapJobLayout = 0;  // layoutGen when the job was started
uint32_t layoutGen = 0;     // bumped by every full redraw; older frames are dropped
bool mapRedrawPending = false;
bool mapFollow = true;
double mapCenterLat = 0, mapCenterLon = 0;
double mapPanLat0 = 0, mapPanLon0 = 0;
int mapPanX0 = 0, mapPanY0 = 0;
float mapPanMpp = 1, mapPanCourse = 0;
uint8_t mapPanOrientation = mapview::NorthUp;
enum class DragKind : uint8_t { None, Lists, Map, Wifi, Targets, Segments, Waypoint } dragKind = DragKind::None;

// A course being dropped on the map: each tap adds a point and joins it to the last.
bool segPlacing = false;
// Looking at a segment leaves its points where they are. Edit mode is what lets a drag move them.
bool segMapEdit = false;
int segPlacePrev = -1;
int* segDraft = nullptr;
int segDraftN = 0;
int segDraftCap = 0;
int* segMade = nullptr;  // targets created for this draft, dropped if it is discarded
int segMadeN = 0;
int segMadeCap = 0;
int wpDrag = -1;
// OpenRowCoach panel is 5 inches at 1280x720, about 116 px per centimetre. A dragged
// waypoint is placed this far above the finger so the point stays visible.
constexpr int WP_LIFT_PX = 116;
// One map frame, with the moving sight and its course left out. Further finger
// movement paints on top of this copy instead of redrawing the water.
uint8_t* wpHold = nullptr;
size_t wpHoldBytes = 0;
bool wpBasePending = false;
bool wpCaptureThis = false;
bool wpHoldReady = false;
bool wpSightMoved = false;
mapview::View wpView;

mapview::View::Pin* pinSnap = nullptr;
int pinSnapCap = 0;
double* routeLatSnap = nullptr;
double* routeLonSnap = nullptr;
int routeSnapCap = 0;

bool growInts(int*& buf, int& cap, int need) {
    if (need <= cap) return true;
    int ncap = cap < 8 ? 8 : cap;
    while (ncap < need) ncap *= 2;
    int* p = (int*)heap_caps_realloc(buf, ncap * sizeof(int), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = (int*)heap_caps_realloc(buf, ncap * sizeof(int), MALLOC_CAP_8BIT);
    if (!p) return false;
    buf = p;
    cap = ncap;
    return true;
}

bool ensureMapSnap(int pins, int route) {
    if (pins > pinSnapCap) {
        int ncap = pinSnapCap < 8 ? 8 : pinSnapCap;
        while (ncap < pins) ncap *= 2;
        auto* p = (mapview::View::Pin*)heap_caps_realloc(pinSnap, ncap * sizeof(mapview::View::Pin),
                                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p)
            p = (mapview::View::Pin*)heap_caps_realloc(pinSnap, ncap * sizeof(mapview::View::Pin), MALLOC_CAP_8BIT);
        if (!p) return false;
        pinSnap = p;
        pinSnapCap = ncap;
    }
    if (route > routeSnapCap) {
        int ncap = routeSnapCap < 8 ? 8 : routeSnapCap;
        while (ncap < route) ncap *= 2;
        double* lat = (double*)heap_caps_realloc(routeLatSnap, ncap * sizeof(double), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!lat) lat = (double*)heap_caps_realloc(routeLatSnap, ncap * sizeof(double), MALLOC_CAP_8BIT);
        if (!lat) return false;
        routeLatSnap = lat;
        double* lon = (double*)heap_caps_realloc(routeLonSnap, ncap * sizeof(double), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!lon) lon = (double*)heap_caps_realloc(routeLonSnap, ncap * sizeof(double), MALLOC_CAP_8BIT);
        if (!lon) return false;
        routeLonSnap = lon;
        routeSnapCap = ncap;
    }
    return true;
}

void mapTaskRun(void*) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        mapview::render(*mapJobCanvas, mapJobView);
        mapJob = MapJob::Done;
    }
}

void startMapTask() {
    xTaskCreatePinnedToCore(mapTaskRun, "map", 8192, nullptr, 1, &mapTask, 0);
}

void editButtonRect(int& x, int& y, int& w, int& h) {
    x = MAPS_BTN_X;
    y = MAPS_BTN_Y;
    w = 150;
    h = MAPS_BTN_H;
}

bool mapCornerHit(int px, int py, void (*rect)(int&, int&, int&, int&)) {
    if (screen != Screen::Map) return false;
    int x, y, w, h;
    rect(x, y, w, h);
    return px >= x && px < x + w && py >= FULL_CAM_Y + y && py < FULL_CAM_Y + y + h;
}

bool editButtonHit(int px, int py) {
    if (segPlacing || segments::selected() < 0) return false;
    return mapCornerHit(px, py, editButtonRect);
}

void placeUndoRect(int& x, int& y, int& w, int& h) {
    x = MAPS_BTN_X;
    y = MAPS_BTN_Y;
    w = 150;
    h = MAPS_BTN_H;
}

void placeSaveRect(int& x, int& y, int& w, int& h) {
    placeUndoRect(x, y, w, h);
    x += w + 12;
}

bool placeButtonHit(int px, int py, bool save) {
    if (!segPlacing || screen != Screen::Map) return false;
    int x, y, w, h;
    if (save) placeSaveRect(x, y, w, h);
    else placeUndoRect(x, y, w, h);
    return px >= x && px < x + w && py >= FULL_CAM_Y + y && py < FULL_CAM_Y + y + h;
}

void pushMap(M5Canvas* cv, int sx, int sy) {
    if (modalOpen()) return;
    // The map renderer runs on a worker. Apply touch feedback here on the
    // UI thread, using the same canvas rectangles as the tap handlers.
    auto highlight = [&](int x, int y, int w, int h, int radius = 10) {
        press::outline(*cv, x, y, w, h, radius, sy - BAR_H, sx);
    };
    if (mapFullShown() && press::touch.visible) {
        bool large = metrics::view().state == metrics::State::Running;
        int x, y, w, h, r = large ? 16 : 12;
        if (mapview::zoomInRect(*cv, x, y, w, h, large)) highlight(x, y, w, h, r);
        if (mapview::zoomOutRect(*cv, x, y, w, h, large)) highlight(x, y, w, h, r);
        if (mapview::orientationRect(*cv, x, y, w, h, large)) highlight(x, y, w, h, r);
        if (!mapFollow && mapview::recenterRect(*cv, x, y, w, h, large)) highlight(x, y, w, h, r);
    }
    cv->setFont(&fonts::FreeSansBold12pt7b);
    cv->setTextSize(1);
    cv->setTextDatum(middle_center);
    if (screen == Screen::Map) {
        int x, y, w, h;
        const char* segName = segments::selectedName();
        if (segName[0] && !segPlacing) {
            editButtonRect(x, y, w, h);
            cv->fillRoundRect(x, y, w, h, 10, segMapEdit ? th->accent : th->btn);
            cv->drawRoundRect(x, y, w, h, 10, th->dim);
            cv->setTextColor(segMapEdit ? th->bg : th->btnText);
            cv->drawString(segMapEdit ? i18n::pick("EDITING", "BEWERKEN") : i18n::pick("EDIT", "BEWERK"), x + w / 2, y + h / 2);
            highlight(x, y, w, h);
            int nx = x + w + 16;
            int nw = cv->width() - nx - 56;
            if (nw > 80) {
                cv->setFont(&fonts::FreeSansBold18pt7b);
                int tw = cv->textWidth(segName);
                int boxW = tw + 48;
                if (boxW > nw) boxW = nw;
                cv->fillRoundRect(nx, y, boxW, h, 10, th->bg);
                cv->drawRoundRect(nx, y, boxW, h, 10, th->accent);
                cv->setTextDatum(middle_left);
                cv->setTextColor(th->accent);
                cv->setClipRect(nx + 8, y, boxW - 16, h);
                cv->drawString(segName, nx + 24, y + h / 2);
                cv->clearClipRect();
                cv->setTextDatum(middle_center);
                cv->setFont(&fonts::FreeSansBold12pt7b);
            }
        }
        if (segPlacing) {
            int ux, uy, uw, uh, vx, vy, vw, vh;
            placeUndoRect(ux, uy, uw, uh);
            placeSaveRect(vx, vy, vw, vh);
            bool ready = segDraftN >= 2;
            cv->fillRoundRect(ux, uy, uw, uh, 10, th->btn);
            cv->drawRoundRect(ux, uy, uw, uh, 10, th->dim);
            cv->setTextColor(segDraftN > 0 ? th->btnText : th->dim);
            cv->drawString(i18n::pick("UNDO", "HERSTEL"), ux + uw / 2, uy + uh / 2);
            if (segDraftN > 0) highlight(ux, uy, uw, uh);
            cv->fillRoundRect(vx, vy, vw, vh, 10, ready ? th->accent : th->btn);
            cv->drawRoundRect(vx, vy, vw, vh, 10, th->dim);
            cv->setTextColor(ready ? th->bg : th->dim);
            cv->drawString(i18n::pick("SAVE", "OPSLAAN"), vx + vw / 2, vy + vh / 2);
            if (ready) highlight(vx, vy, vw, vh);
            cv->setTextDatum(middle_left);
            cv->setTextColor(th->label);
            char cap[40];
            if (segDraftN >= 2) {
                float len = segments::lengthAlong(segDraft, segDraftN);
                snprintf(cap, sizeof(cap), i18n::pick("%d m along", "%d m op route"), len < 0 ? 0 : (int)lroundf(len));
            } else if (segDraftN == 1) {
                snprintf(cap, sizeof(cap), "%s", i18n::pick("Tap the next point", "Tik op het volgende punt"));
            } else {
                snprintf(cap, sizeof(cap), "%s", i18n::pick("Tap the map to add a point", "Tik op de kaart voor een nieuw punt"));
            }
            cv->setClipRect(vx + vw + 16, vy, cv->width() - (vx + vw + 28), uh);
            cv->drawString(cap, vx + vw + 16, vy + uh / 2);
            cv->clearClipRect();
        }
    }
    fb::push(*cv, sx, sy);
}

void fillLiveMapView(mapview::View& mv, bool full, int canvasW) {
    const Settings& s = settings::get();
    gps::Snapshot g = gps::get();
    mv.lat = g.lat;
    mv.lon = g.lon;
    mv.course = g.course;
    mv.haveFix = g.fix;
    mv.orientation = s.mapOrientation;
    mv.showControls = full;
    mv.largeControls = full && metrics::view().state == metrics::State::Running;
    mv.followBoat = mapFollow;
    mv.centerLat = mapCenterLat;
    mv.centerLon = mapCenterLon;
    mv.showRecenter = full && !mapFollow;
    mv.day = s.dayTheme;
    int zi = s.mapZoom < cfg::MAP_ZOOM_COUNT ? s.mapZoom : cfg::MAP_ZOOM_DEFAULT;
    mv.metersPerPixel = cfg::MAP_ZOOM_M[zi] / (float)canvasW;
    int pinN = targets::count();
    int routeN = 0;
    const segments::Segment* liveSeg = nullptr;
    if (segPlacing) routeN = segDraftN;
    else if (segments::selected() >= 0) {
        liveSeg = segments::get(segments::selected());
        if (liveSeg) routeN = liveSeg->count;
    }
    mv.pins = nullptr;
    mv.pinCount = 0;
    mv.routeLat = nullptr;
    mv.routeLon = nullptr;
    mv.routeCount = 0;
    mv.routeNext = 0;
    mv.showStartLine = false;
    mv.showFinishLine = false;
    if (!ensureMapSnap(pinN, routeN)) return;
    int sel = targets::selected();
    for (int i = 0; i < pinN; i++) {
        const targets::Target* t = targets::get(i);
        if (!t) continue;
        pinSnap[i].lat = t->lat;
        pinSnap[i].lon = t->lon;
        bool inDraft = false;
        bool onRoute = false;
        if (segPlacing) {
            for (int k = 0; k < segDraftN; k++)
                if (segDraft[k] == i) inDraft = true;
        } else if (liveSeg) {
            for (int k = 0; k < liveSeg->count; k++)
                if (liveSeg->point[k] == i) onRoute = true;
        }
        pinSnap[i].selected = inDraft || i == sel;
        pinSnap[i].editing = inDraft || (onRoute && segMapEdit);
        strlcpy(pinSnap[i].name, t->name, sizeof(pinSnap[i].name));
    }
    mv.pins = pinSnap;
    mv.pinCount = pinN;
    if (segPlacing) {
        for (int i = 0; i < routeN; i++) {
            const targets::Target* t = targets::get(segDraft[i]);
            if (!t) {
                routeN = i;
                break;
            }
            routeLatSnap[i] = t->lat;
            routeLonSnap[i] = t->lon;
        }
        mv.routeLat = routeLatSnap;
        mv.routeLon = routeLonSnap;
        mv.routeCount = routeN;
        mv.routeNext = -1;
        if (routeN >= 2) {
            mv.showStartLine = segments::startLineBetween(routeLatSnap[0], routeLonSnap[0], routeLatSnap[1],
                                                           routeLonSnap[1], mv.lineLat[0], mv.lineLon[0],
                                                           mv.lineLat[1], mv.lineLon[1]);
            mv.showFinishLine = segments::finishLineBetween(
                routeLatSnap[routeN - 2], routeLonSnap[routeN - 2], routeLatSnap[routeN - 1], routeLonSnap[routeN - 1],
                mv.finishLat[0], mv.finishLon[0], mv.finishLat[1], mv.finishLon[1]);
        }
    } else if (liveSeg) {
        if (g.lat != 0 || g.lon != 0) segments::track(g.lat, g.lon);
        for (int i = 0; i < routeN; i++) {
            const targets::Target* t = targets::get(liveSeg->point[i]);
            if (!t) {
                routeN = i;
                break;
            }
            routeLatSnap[i] = t->lat;
            routeLonSnap[i] = t->lon;
        }
        mv.routeLat = routeLatSnap;
        mv.routeLon = routeLonSnap;
        mv.routeCount = routeN;
        int nx = segments::nextPoint();
        mv.routeNext = nx < 0 ? 0 : nx;
        mv.showStartLine = segments::startLine(mv.lineLat[0], mv.lineLon[0], mv.lineLat[1], mv.lineLon[1]);
        mv.showFinishLine = segments::finishLine(mv.finishLat[0], mv.finishLon[0], mv.finishLat[1], mv.finishLon[1]);
    }
    mv.omitPin = wpBasePending && wpDrag >= 0 ? wpDrag : -1;
    mv.omitRoute = wpBasePending && wpDrag >= 0;
}

void refreshDragCourse() {
    if (wpDrag >= 0 && wpDrag < pinSnapCap) {
        const targets::Target* moved = targets::get(wpDrag);
        if (moved) {
            pinSnap[wpDrag].lat = moved->lat;
            pinSnap[wpDrag].lon = moved->lon;
        }
    }
    int routeN = 0;
    if (segPlacing) {
        routeN = segDraftN < routeSnapCap ? segDraftN : routeSnapCap;
        for (int i = 0; i < routeN; i++) {
            const targets::Target* t = targets::get(segDraft[i]);
            if (!t) {
                routeN = i;
                break;
            }
            routeLatSnap[i] = t->lat;
            routeLonSnap[i] = t->lon;
        }
        wpView.routeNext = -1;
        wpView.showStartLine = false;
        wpView.showFinishLine = false;
        if (routeN >= 2) {
            wpView.showStartLine = segments::startLineBetween(
                routeLatSnap[0], routeLonSnap[0], routeLatSnap[1], routeLonSnap[1], wpView.lineLat[0], wpView.lineLon[0],
                wpView.lineLat[1], wpView.lineLon[1]);
            wpView.showFinishLine = segments::finishLineBetween(
                routeLatSnap[routeN - 2], routeLonSnap[routeN - 2], routeLatSnap[routeN - 1], routeLonSnap[routeN - 1],
                wpView.finishLat[0], wpView.finishLon[0], wpView.finishLat[1], wpView.finishLon[1]);
        }
    } else {
        wpView.showStartLine = false;
        wpView.showFinishLine = false;
        const segments::Segment* live = segments::selected() >= 0 ? segments::get(segments::selected()) : nullptr;
        if (live) {
            routeN = live->count < routeSnapCap ? live->count : routeSnapCap;
            for (int i = 0; i < routeN; i++) {
                const targets::Target* t = targets::get(live->point[i]);
                if (!t) {
                    routeN = i;
                    break;
                }
                routeLatSnap[i] = t->lat;
                routeLonSnap[i] = t->lon;
            }
            int nx = segments::nextPoint();
            wpView.routeNext = nx < 0 ? 0 : nx;
            wpView.showStartLine = segments::startLine(wpView.lineLat[0], wpView.lineLon[0], wpView.lineLat[1],
                                                        wpView.lineLon[1]);
            wpView.showFinishLine =
                segments::finishLine(wpView.finishLat[0], wpView.finishLon[0], wpView.finishLat[1], wpView.finishLon[1]);
        }
    }
    wpView.routeLat = routeLatSnap;
    wpView.routeLon = routeLonSnap;
    wpView.routeCount = routeN;
    wpView.pins = pinSnap;
    wpView.omitPin = wpDrag;
    wpView.omitRoute = true;
}

void paintFrozenSight(M5Canvas* cv, int sx, int sy) {
    if (!cv || !wpHold || !cv->getBuffer()) return;
    memcpy(cv->getBuffer(), wpHold, wpHoldBytes);
    refreshDragCourse();
    mapview::paintCourse(*cv, wpView);
    pushMap(cv, sx, sy);
}

void drawMapContent() {
    if (forceRedraw && !wpHoldReady && !wpBasePending) {
        layoutGen++;
        mapRedrawPending = true;
    }
    int sx, sy;
    bool full;
    M5Canvas* cv = mapCanvasFor(sx, sy, full);

    if (mapJob == MapJob::Done) {
        bool current = cv && cv == mapJobCanvas && mapJobLayout == layoutGen;
        bool take = current && wpCaptureThis && wpHold;
        mapJob = MapJob::Idle;
        // The gap before the next frame starts now, so the map task never hogs its core.
        lastMap = millis();
        if (take) {
            memcpy(wpHold, cv->getBuffer(), wpHoldBytes);
            wpHoldReady = true;
            wpBasePending = false;
            wpCaptureThis = false;
            wpSightMoved = true;
        } else if (current) {
            pushMap(cv, sx, sy);
        }
        if (!take && wpCaptureThis) {
            wpCaptureThis = false;
            mapRedrawPending = true;
            lastMap = 0;
        }
    }
    if (wpHoldReady) {
        if (wpSightMoved && cv) {
            paintFrozenSight(cv, sx, sy);
            wpSightMoved = false;
        }
        return;
    }
    if (!cv || mapJob != MapJob::Idle) return;
    if (!mapRedrawPending && millis() - lastMap < cfg::MAP_FRAME_MS) return;
    mapRedrawPending = false;

    if (!full && !mapdata::held()) mapFollow = true;
    mapview::View mv;
    fillLiveMapView(mv, full, cv->width());
    if (wpBasePending) {
        wpView = mv;
        wpCaptureThis = true;
    }
    mapJobCanvas = cv;
    mapJobView = mv;
    mapJobLayout = layoutGen;
    mapJob = MapJob::Drawing;
    xTaskNotifyGive(mapTask);
}

void cyclePip() {
    Settings& s = settings::get();
    s.pipMode = (uint8_t)((s.pipMode + 1) % 3);
    settings::save();
    if ((s.pipMode != PipMap || !s.camFull) && !mapdata::held()) mapFollow = true;
    clearScreen();
    updateCamera();
}

void togglePipFull() {
    Settings& s = settings::get();
    s.camFull = !s.camFull;
    settings::save();
    if (!s.camFull && !mapdata::held()) mapFollow = true;
    clearScreen();
    updateCamera();
}

void recenterMap() {
    mapdata::release();
    mapFollow = true;
    mapRedrawPending = true;
    forceRedraw = true;
}

void addTargetAt(int cx, int cy) {
    mapview::View mv;
    fillLiveMapView(mv, true, mapC.width());
    double lat = 0, lon = 0;
    if (!mapview::latLonAt(mv, mapC.width(), mapC.height(), (float)cx, (float)cy, lat, lon)) {
        showHint(i18n::pick("No map to mark", "Geen kaart om op te markeren"));
        return;
    }
    if (!targets::add(lat, lon)) {
        showHint(i18n::pick("Could not save that point", "Punt opslaan mislukt"));
        return;
    }
    char msg[32];
    snprintf(msg, sizeof(msg), i18n::pick("Target %s", "Doel %s"), targets::selectedName());
    showHint(msg);
    mapRedrawPending = true;
}

void boatLatLon(double& lat, double& lon) {
    gps::Snapshot g = gps::get();
    if (g.fix) {
        lat = g.lat;
        lon = g.lon;
        return;
    }
    if (!mapdata::centerLatLon(lat, lon)) lat = lon = 0;
}

bool mapControlHit(int px, int py) {
    if (!mapFullShown()) return false;
    bool large = metrics::view().state == metrics::State::Running;
    int bx, by, bw, bh;
    auto hit = [&](int x, int y, int w, int h) {
        return px >= x && px < x + w && py >= FULL_CAM_Y + y && py < FULL_CAM_Y + y + h;
    };
    if (mapview::zoomInRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) return true;
    if (mapview::zoomOutRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) return true;
    if (mapview::orientationRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) return true;
    if (!mapFollow && mapview::recenterRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) return true;
    if (editButtonHit(px, py)) return true;
    if (placeButtonHit(px, py, false) || placeButtonHit(px, py, true)) return true;
    return false;
}

void cycleOrientation() {
    Settings& s = settings::get();
    s.mapOrientation = (uint8_t)((s.mapOrientation + 1) % mapview::ORIENTATION_COUNT);
    settings::save();
    forceRedraw = true;
}

void adjustZoom(int delta) {
    Settings& s = settings::get();
    int z = (int)s.mapZoom + delta;
    if (z < 0) z = 0;
    if (z >= cfg::MAP_ZOOM_COUNT) z = cfg::MAP_ZOOM_COUNT - 1;
    if (z != s.mapZoom) {
        s.mapZoom = (uint8_t)z;
        settings::save();
        forceRedraw = true;
    }
}

// If the tap hit an on-map zoom or orientation button, handle it. Returns true if consumed.
bool handleMapControlTap(int px, int py) {
    if (!mapFullShown()) return false;
    bool large = metrics::view().state == metrics::State::Running;
    int bx, by, bw, bh;
    auto hit = [&](int x, int y, int w, int h) {
        return px >= x && px < x + w && py >= FULL_CAM_Y + y && py < FULL_CAM_Y + y + h;
    };
    if (mapview::zoomInRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) {
        adjustZoom(-1);  // smaller span = closer in
        return true;
    }
    if (mapview::zoomOutRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) {
        adjustZoom(+1);  // larger span = further out
        return true;
    }
    if (mapview::orientationRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) {
        cycleOrientation();
        return true;
    }
    if (!mapFollow && mapview::recenterRect(mapC, bx, by, bw, bh, large) && hit(bx, by, bw, bh)) {
        recenterMap();
        return true;
    }
    return false;
}

// ---- GPS screen ------------------------------------------------------------
// Same tile grid as the main screen: four large tiles, then four small ones.

void drawGpsTile(int slot, int x, int y, bool big, const char* label, const char* unit, const char* value,
                 uint16_t color, bool numeric, int unitColor = -1) {
    char key[96];
    snprintf(key, sizeof(key), "g|%s|%s|%s|%u|%d", label, unit, value, (unsigned)color, unitColor);
    if (!changed(tileCache[slot], key)) return;
    M5Canvas& c = big ? bigC : smallC;
    c.fillSprite(th->bg);
    c.drawRoundRect(4, 4, c.width() - 8, c.height() - 8, 14, th->dim);
    c.setFont(big ? &fonts::FreeSansBold18pt7b : &fonts::FreeSansBold12pt7b);
    c.setTextSize(1);
    c.setTextColor(th->label);
    c.setTextDatum(top_left);
    c.drawString(label, 20, big ? 16 : 12);
    if (unitColor >= 0) c.setTextColor((uint16_t)unitColor);
    c.setTextDatum(top_right);
    c.drawString(unit, c.width() - 20, big ? 16 : 12);
    if (numeric) {
        drawValue(c, value, big ? 56 : 38, big ? 3.6f : 1.15f, color);
    } else {
        int top = big ? 64 : 34;
        c.setTextColor(color);
        c.setTextDatum(middle_center);
        c.setFont(&fonts::FreeSansBold24pt7b);
        float s = 1;
        int tw = c.textWidth(value);
        int fh = c.fontHeight();
        if (tw > 0 && fh > 0) {
            s = fminf((c.width() - 48) / (float)tw, (c.height() - top - 16) / (float)fh);
            s = fminf(s, big ? 2.2f : 1.15f);
        }
        c.setTextSize(s);
        c.drawString(value, c.width() / 2, top + (c.height() - top) / 2);
    }
    fb::push(c, x, y);
}

void drawGps() {
    gps::Snapshot g = gps::get();
    char unit[24], value[28];

    const char* state = i18n::pick("NO LINK", "GEEN LINK");
    uint16_t stateColor = th->warn;
    if (!g.connected && g.scanning) {
        state = i18n::pick("SCANNING", "SCANNEN");
        stateColor = th->caution;
    } else if (g.connected && g.baud == 0) {
        state = "SIM";
        stateColor = th->fg;
    } else if (g.fix) {
        state = "FIX";
        stateColor = th->ok;
    } else if (g.connected) {
        state = i18n::pick("SEARCHING", "ZOEKEN");
        stateColor = th->warn;
    }
    if (g.rxPin && g.baud) snprintf(unit, sizeof(unit), "G%d   %lu", g.rxPin, (unsigned long)g.baud);
    else if (g.baud) snprintf(unit, sizeof(unit), "%lu", (unsigned long)g.baud);
    else unit[0] = '\0';
    drawGpsTile(0, 0, BAR_H, true, "GPS", unit, state, stateColor, false);

    snprintf(value, sizeof(value), "%d", g.sats);
    uint16_t sky = g.fix ? th->ok : g.sats > 0 ? th->caution : g.connected ? th->warn : th->fg;
    drawGpsTile(1, BIG_W, BAR_H, true, i18n::pick("SATELLITES", "SATELLIETEN"), i18n::pick("used", "gebruikt"), value, sky, true);

    if (g.hdop < 90) snprintf(value, sizeof(value), "%.1f", g.hdop);
    else snprintf(value, sizeof(value), "--");
    uint16_t hdopColor = g.hdop <= cfg::GPS_MAX_HDOP ? th->ok : g.connected ? th->warn : th->fg;
    snprintf(unit, sizeof(unit), "max %.0f", cfg::GPS_MAX_HDOP);
    drawGpsTile(2, 0, BAR_H + BIG_H, true, "HDOP", unit, value, hdopColor, true);

    if (g.fix) snprintf(value, sizeof(value), "%.1f", g.speed);
    else snprintf(value, sizeof(value), "--");
    drawGpsTile(3, BIG_W, BAR_H + BIG_H, true, i18n::pick("SPEED", "SNELHEID"), "m/s", value, th->fg, true);

    if (g.fix) snprintf(value, sizeof(value), "%.0f", g.course);
    else snprintf(value, sizeof(value), "--");
    drawGpsTile(4, 0, SMALL_Y, false, i18n::pick("COURSE", "KOERS"), i18n::pick("deg", "gr"), value, th->fg, true);

    if (g.timeValid) snprintf(value, sizeof(value), "%02u:%02u:%02u", g.hour, g.minute, g.second);
    else snprintf(value, sizeof(value), "--");
    drawGpsTile(5, SMALL_W, SMALL_Y, false, i18n::pick("TIME", "TIJD"), "UTC", value, th->fg, true);

    if (g.updateHz > 0) snprintf(value, sizeof(value), "%.1f", g.updateHz);
    else snprintf(value, sizeof(value), "--");
    int signalUnit = g.failed ? (int)th->caution : -1;
    drawGpsTile(6, 2 * SMALL_W, SMALL_Y, false, i18n::pick("SIGNAL", "SIGNAAL"),
                g.failed ? i18n::pick("bad", "slecht") : "Hz", value,
                g.failed ? th->caution : th->fg, true, signalUnit);

    if (g.lat != 0 || g.lon != 0) snprintf(value, sizeof(value), "%.4f, %.4f", g.lat, g.lon);
    else snprintf(value, sizeof(value), "--");
    drawGpsTile(7, 3 * SMALL_W, SMALL_Y, false, i18n::pick("POSITION", "POSITIE"), "", value, th->fg, g.lat == 0 && g.lon == 0);
}

// ---- input -----------------------------------------------------------------

void clearScreen() {
    press::touch.cancel();
    M5.Display.fillRect(0, BAR_H, W, H - BAR_H, th->bg);
    forceRedraw = true;
}

void cancelPlaceSegment();

void setScreen(Screen next) {
    if (next == screen) return;
    pending = {};
    if (screen == Screen::OarSeats) {
        if (oarBack == Screen::Crew && !oarsetup::leave()) return;
        cancelOarPairing();
        if (oartestui::visible()) oartestui::close();
        if (oarcontrolui::visible()) oarcontrolui::close();
    }
    raceStart.offer(-1);
    if (segPlacing && next != Screen::Map) cancelPlaceSegment();
    if (screen == Screen::Maps) {
        mapsui::leave();
        net::disconnect();  // deferred while a transfer drains
    }
    if (screen == Screen::Sessions) sessionsui::leave();
    if (screen == Screen::Training) trainingui::leave();
    if (screen == Screen::Settings) {
        stravaPage = StravaPage::Closed;
        leaveWifiTab();
        if (next != Screen::Maps) net::disconnect();
    }
    screen = next;
    if (screen == Screen::OarSeats && oarBack == Screen::Crew) enterSeatSetup();
    if (screen == Screen::Settings && settingsTab == TAB_WIFI) enterWifiTab();
    if (screen == Screen::Sessions) sessionsui::enter();
    if (screen == Screen::Training) trainingui::enter();
    if (screen == Screen::Maps) {
        mapsui::enter();
        net::cancelDisconnect();
        if (net::state() == net::State::Off && net::hasStoredNetwork()) net::connect(nullptr, nullptr, Serial);
    }
    dragging = false;
    if (next != Screen::Map && next != Screen::Targets && next != Screen::Segments && !mapdata::held())
        mapFollow = true;
    clearScreen();
    updateCamera();
}

void openGps() {
    if (screen == Screen::Gps) return;
    gpsBack = screen;
    setScreen(Screen::Gps);
}

void closeGps() {
    setScreen(gpsBack == Screen::Gps ? Screen::Home : gpsBack);
}

constexpr int TGT_HEAD = 80;
constexpr int TGT_ROW = 84;
constexpr int TGT_BTN_W = 150;
int tgtScroll = 0;
int tgtDragY = 0;
int tgtScroll0 = 0;
int tgtEdit = -1;  // row whose name is on the keyboard, or -1
int tgtConfirm = -1;
uint32_t tgtConfirmUntil = 0;

int tgtDeleteX() { return W - 20 - TGT_BTN_W; }
int tgtRenameX() { return tgtDeleteX() - 12 - TGT_BTN_W; }

int tgtMaxScroll() {
    int extra = targets::count() * TGT_ROW - ((BTN_Y - BAR_H) - TGT_HEAD);
    return extra > 0 ? extra : 0;
}

constexpr int COURSE_TAB_X = 16, COURSE_TAB_W = 280, COURSE_TAB_GAP = 12, COURSE_TAB_Y = 12, COURSE_TAB_H = 56;

int courseTabAt(int x, int cy) {
    if (cy < COURSE_TAB_Y || cy >= COURSE_TAB_Y + COURSE_TAB_H) return -1;
    if (x >= COURSE_TAB_X && x < COURSE_TAB_X + COURSE_TAB_W) return 0;
    int targetsX = COURSE_TAB_X + COURSE_TAB_W + COURSE_TAB_GAP;
    if (x >= targetsX && x < targetsX + COURSE_TAB_W) return 1;
    return -1;
}

void drawCourseTabs(M5Canvas& c, bool targetsOn) {
    auto tab = [&](int i, const char* label, bool on) {
        int x = COURSE_TAB_X + i * (COURSE_TAB_W + COURSE_TAB_GAP);
        c.fillRoundRect(x, COURSE_TAB_Y, COURSE_TAB_W, COURSE_TAB_H, 14, on ? th->accent : th->btn);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_center);
        c.setTextColor(on ? th->bg : th->btnText);
        c.drawString(label, x + COURSE_TAB_W / 2, COURSE_TAB_Y + COURSE_TAB_H / 2);
        press::outline(c, x, COURSE_TAB_Y, COURSE_TAB_W, COURSE_TAB_H, 14);
    };
    tab(0, i18n::pick("SEGMENTS", "TRAJECTEN"), !targetsOn);
    tab(1, i18n::pick("TARGETS", "DOELEN"), targetsOn);
}

void openTargets() {
    if (race.live) return showHint(i18n::pick("Stop the race to edit targets", "Stop de race om doelen te wijzigen"));
    if (screen == Screen::Targets) return;
    tgtBack = screen == Screen::Segments ? segBack : screen;
    tgtScroll = 0;
    tgtConfirm = -1;
    tgtEdit = -1;
    setScreen(Screen::Targets);
}

void closeTargets() {
    if (tgtConfirm >= 0) {
        tgtConfirm = -1;
        forceRedraw = true;
        return;
    }
    tgtEdit = -1;
    setScreen(tgtBack == Screen::Targets ? Screen::Map : tgtBack);
}

void drawTargets() {
    if (tgtEdit >= 0) {
        uint32_t pass = 0;
        for (const char* p = osk::text(); *p; ++p) pass = pass * 33 + (uint8_t)*p;
        char ekey[24];
        snprintf(ekey, sizeof(ekey), "%d|%lu", tgtEdit, (unsigned long)pass);
        static char eshown[24];
        if (!forceRedraw && strcmp(eshown, ekey) == 0) return;
        strlcpy(eshown, ekey, sizeof(eshown));
        M5Canvas& c = wifiC;
        c.fillSprite(th->bg);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        const targets::Target* t = targets::get(tgtEdit);
        char title[56];
        snprintf(title, sizeof(title), i18n::pick("Rename %s", "Hernoem %s"), t ? t->name : "");
        c.drawString(title, 24, 28);
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::draw(c, 48, pal);
        fb::push(c, 0, BAR_H);
        return;
    }
    if (tgtConfirm >= 0 && millis() > tgtConfirmUntil) tgtConfirm = -1;
    if (tgtScroll > tgtMaxScroll()) tgtScroll = tgtMaxScroll();
    gps::Snapshot g = gps::get();
    bool have = g.lat != 0 || g.lon != 0;
    static char key[768];
    int pos = snprintf(key, sizeof(key), "%d|%d|%d|%d|", targets::selected(), tgtScroll, targets::count(),
                       tgtConfirm);
    for (int i = 0; i < targets::count() && pos < (int)sizeof(key) - 16; i++) {
        const targets::Target* t = targets::get(i);
        int metres = have && t ? (int)lroundf(targets::metresBetween(g.lat, g.lon, t->lat, t->lon)) : -1;
        pos += snprintf(key + pos, sizeof(key) - pos, "%s,%d;", t ? t->name : "", metres);
    }
    static char shown[768];
    if (!forceRedraw && strcmp(shown, key) == 0) return;
    strlcpy(shown, key, sizeof(shown));

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    drawCourseTabs(c, true);
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(middle_right);
    c.setTextColor(th->label);
    c.drawString(i18n::pick("Hold the map to add", "Houd de kaart ingedrukt om toe te voegen"), W - 24,
                 COURSE_TAB_Y + COURSE_TAB_H / 2);
    c.drawFastHLine(0, TGT_HEAD - 1, W, th->dim);

    int n = targets::count();
    if (n == 0) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->label);
        c.drawString(i18n::pick("No targets yet", "Nog geen doelen"), 24, TGT_HEAD + 48);
    }
    for (int i = 0; i < n; i++) {
        int ry = TGT_HEAD + i * TGT_ROW - tgtScroll;
        if (ry < TGT_HEAD || ry >= c.height()) continue;
        const targets::Target* t = targets::get(i);
        if (!t) continue;
        c.drawFastHLine(0, ry + TGT_ROW - 1, W, th->dim);
        bool on = i == targets::selected();
        char dist[24] = "--";
        if (have) snprintf(dist, sizeof(dist), "%d m",
                           (int)lroundf(targets::metresBetween(g.lat, g.lon, t->lat, t->lon)));
        int rx = tgtRenameX();
        int dx = tgtDeleteX();
        int nameW = rx - 120;
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        if (c.textWidth(t->name) > nameW) c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(on ? th->accent : th->fg);
        c.setClipRect(16, ry, nameW, TGT_ROW);
        c.drawString(t->name, 24, ry + TGT_ROW / 2);
        c.clearClipRect();
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_right);
        c.setTextColor(th->label);
        c.drawString(dist, rx - 16, ry + TGT_ROW / 2);
        auto textBtn = [&](int x, const char* label, bool armed) {
            c.fillSmoothRoundRect(x, ry + (TGT_ROW - 52) / 2, TGT_BTN_W, 52, 12, armed ? th->warn : th->btn);
            press::outline(c, x, ry + (TGT_ROW - 52) / 2, TGT_BTN_W, 52, 12);
            c.setTextDatum(middle_center);
            c.setTextColor(armed ? TFT_WHITE : th->btnText);
            c.drawString(label, x + TGT_BTN_W / 2, ry + TGT_ROW / 2);
        };
        textBtn(rx, i18n::pick("RENAME", "HERNOEM"), false);
        textBtn(dx, i18n::pick("DELETE", "WIS"), i == tgtConfirm);
    }
    fb::push(c, 0, BAR_H);
}

void onTargetsTap(int x, int y) {
    int cy = y - BAR_H;
    if (tgtEdit >= 0) {
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::Result r = osk::tap(x, cy, W, 48);
        if (r == osk::Result::Save) {
            if (targets::rename(tgtEdit, osk::text())) tgtEdit = -1;
            else showHint(i18n::pick("A target needs a name", "Een doel heeft een naam nodig"));
        } else if (r == osk::Result::Cancel) {
            tgtEdit = -1;
        }
        forceRedraw = true;
        return;
    }
    if (cy < TGT_HEAD) {
        if (courseTabAt(x, cy) == 0) openSegments();
        return;
    }
    int i = (cy - TGT_HEAD + tgtScroll) / TGT_ROW;
    if (!targets::get(i)) return;
    if (x >= tgtDeleteX()) {
        if (tgtConfirm == i && millis() <= tgtConfirmUntil) {
            tgtConfirm = -1;
            if (tgtEdit == i) tgtEdit = -1;
            targets::remove(i);
            if (tgtScroll > tgtMaxScroll()) tgtScroll = tgtMaxScroll();
            mapRedrawPending = true;
        } else {
            tgtConfirm = i;
            tgtConfirmUntil = millis() + 4000;
            showHint(i18n::pick("Tap DELETE again to remove it", "Tik nogmaals op WIS om te verwijderen"));
        }
        forceRedraw = true;
        return;
    }
    tgtConfirm = -1;
    if (x >= tgtRenameX()) {
        const targets::Target* t = targets::get(i);
        tgtEdit = i;
        osk::start(t ? t->name : "", targets::NAME_LEN - 1);
        forceRedraw = true;
        return;
    }
    targets::select(targets::selected() == i ? -1 : i);
    if (targets::selected() >= 0) {
        char msg[32];
        snprintf(msg, sizeof(msg), i18n::pick("Target %s", "Doel %s"), targets::selectedName());
        showHint(msg);
    }
    mapRedrawPending = true;
}

constexpr int SEG_HEAD = 80;
constexpr int SEG_BUILD_HEAD = 108;
constexpr int SEG_ROW = 90;
constexpr int SEG_ICON = 74;
int segScroll = 0;
int segDragY = 0;
int segScroll0 = 0;
int segRename = -1;   // segment whose name is on the keyboard, or -1
int segEdit = -1;     // segment being rebuilt, or -1 for a new one
int segConfirm = -1;
uint32_t segConfirmUntil = 0;
int segCopy = -1;  // segment waiting for same-order or reversed copy, or -1
bool segBuilding = false;

int segDeleteX() { return W - 20 - SEG_ICON; }
int segRenameX() { return segDeleteX() - 16 - SEG_ICON; }
int segEditX() { return segRenameX() - 16 - SEG_ICON; }
int segCopyX() { return segEditX() - 16 - SEG_ICON; }
int segActionX() { return W - 16 - 150; }

int segHead() { return segBuilding ? SEG_BUILD_HEAD : SEG_HEAD; }

int segMaxScroll() {
    int rows = segBuilding ? targets::count() : segments::count();
    int extra = rows * SEG_ROW - ((BTN_Y - BAR_H) - segHead());
    return extra > 0 ? extra : 0;
}

void openSegments() {
    if (race.live) return showHint(i18n::pick("Stop the race to change course", "Stop de race om van traject te wisselen"));
    if (screen == Screen::Segments) return;
    raceStart.skipped = -1;  // the list can change segment indexes
    segBack = screen == Screen::Targets ? tgtBack : screen;
    if (screen != Screen::Targets) {
        segScroll = 0;
        segBuilding = false;
        segRename = -1;
        segConfirm = -1;
        segCopy = -1;
    }
    setScreen(Screen::Segments);
}

void closeSegments() {
    if (segCopy >= 0) {
        segCopy = -1;
        forceRedraw = true;
        return;
    }
    if (segConfirm >= 0) {
        segConfirm = -1;
        forceRedraw = true;
        return;
    }
    if (segRename >= 0) {
        segRename = -1;
        forceRedraw = true;
        return;
    }
    if (segBuilding) {
        segBuilding = false;
        segScroll = 0;
        forceRedraw = true;
        return;
    }
    setScreen(segBack == Screen::Segments ? Screen::Map : segBack);
}

void startSegmentBuilder(int editIndex) {
    segBuilding = true;
    segEdit = editIndex;
    segDraftN = 0;
    segScroll = 0;
    if (editIndex >= 0) {
        const segments::Segment* s = segments::get(editIndex);
        if (s && growInts(segDraft, segDraftCap, s->count)) {
            segDraftN = s->count;
            for (int i = 0; i < segDraftN; i++) segDraft[i] = s->point[i];
        }
    }
    forceRedraw = true;
}

int draftOrder(int targetIndex) {
    for (int i = 0; i < segDraftN; i++)
        if (segDraft[i] == targetIndex) return i;
    return -1;
}

bool fingerOnMap(int sx, int sy, double& lat, double& lon, float& mpp) {
    int ox, oy;
    bool full;
    M5Canvas* cv = mapCanvasFor(ox, oy, full);
    if (!cv || !full) return false;
    mapview::View mv;
    const Settings& s = settings::get();
    gps::Snapshot g = gps::get();
    mv.lat = g.lat;
    mv.lon = g.lon;
    mv.course = g.course;
    mv.haveFix = g.fix;
    mv.orientation = s.mapOrientation;
    mv.followBoat = mapFollow;
    mv.centerLat = mapCenterLat;
    mv.centerLon = mapCenterLon;
    int zi = s.mapZoom < cfg::MAP_ZOOM_COUNT ? s.mapZoom : cfg::MAP_ZOOM_DEFAULT;
    mv.metersPerPixel = cfg::MAP_ZOOM_M[zi] / (float)cv->width();
    mpp = mv.metersPerPixel;
    return mapview::latLonAt(mv, cv->width(), cv->height(), (float)(sx - ox), (float)(sy - oy), lat, lon);
}

int nearestPoint(double lat, double lon, const int* ids, int nids, float radiusM) {
    int best = -1;
    float bestD = radiusM;
    for (int i = 0; i < nids; i++) {
        const targets::Target* t = targets::get(ids[i]);
        if (!t) continue;
        float d = targets::metresBetween(lat, lon, t->lat, t->lon);
        if (d <= bestD) {
            bestD = d;
            best = ids[i];
        }
    }
    return best;
}

int waypointUnder(int sx, int sy) {
    if (!segPlacing && !segMapEdit) return -1;
    double lat, lon;
    float mpp;
    if (!fingerOnMap(sx, sy, lat, lon, mpp)) return -1;
    // Editable waypoints are drawn at triple size, so the grab radius grows with them.
    float radius = fmaxf(16.f, 144.f * mpp);
    if (segPlacing) return nearestPoint(lat, lon, segDraft, segDraftN, radius);
    const segments::Segment* s = segments::selected() >= 0 ? segments::get(segments::selected()) : nullptr;
    if (!s || s->count < 1) return -1;
    int best = -1;
    float bestD = radius;
    for (int i = 0; i < s->count; i++) {
        const targets::Target* t = targets::get(s->point[i]);
        if (!t) continue;
        float d = targets::metresBetween(lat, lon, t->lat, t->lon);
        if (d <= bestD) {
            bestD = d;
            best = s->point[i];
        }
    }
    return best;
}

void discardMade() {
    bool again = true;
    while (again) {
        again = false;
        int best = -1, bestAt = -1;
        for (int i = 0; i < segMadeN; i++) {
            int idx = segMade[i];
            if (segments::usesTarget(idx)) continue;
            if (idx > best) {
                best = idx;
                bestAt = i;
            }
        }
        if (best < 0) break;
        targets::remove(best);
        for (int i = bestAt; i < segMadeN - 1; i++) segMade[i] = segMade[i + 1];
        segMadeN--;
        for (int i = 0; i < segMadeN; i++)
            if (segMade[i] > best) segMade[i]--;
        for (int i = 0; i < segDraftN; i++)
            if (segDraft[i] > best) segDraft[i]--;
        again = true;
    }
    segMadeN = 0;
    segDraftN = 0;
}

void cancelPlaceSegment() {
    if (!segPlacing) return;
    segPlacing = false;
    discardMade();
    int prev = segPlacePrev;
    segPlacePrev = -1;
    if (prev >= 0 && prev < segments::count()) segments::select(prev);
    mapRedrawPending = true;
}

void beginPlaceSegment() {
    segMapEdit = false;
    segPlacePrev = segments::selected();
    if (segPlacePrev >= 0) segments::select(-1);
    segPlacing = true;
    segBuilding = false;
    segDraftN = 0;
    segMadeN = 0;
    setScreen(Screen::Map);
    showHint(i18n::pick("Tap the map to add a point", "Tik op de kaart voor een nieuw punt"));
    mapRedrawPending = true;
}

void undoSegmentPoint() {
    if (segDraftN <= 0) return;
    int idx = segDraft[segDraftN - 1];
    segDraftN--;
    int madeAt = -1;
    for (int i = 0; i < segMadeN; i++)
        if (segMade[i] == idx) madeAt = i;
    bool still = draftOrder(idx) >= 0;
    if (madeAt >= 0 && !still && !segments::usesTarget(idx)) {
        for (int i = madeAt; i < segMadeN - 1; i++) segMade[i] = segMade[i + 1];
        segMadeN--;
        targets::remove(idx);
        for (int i = 0; i < segDraftN; i++)
            if (segDraft[i] > idx) segDraft[i]--;
        for (int i = 0; i < segMadeN; i++)
            if (segMade[i] > idx) segMade[i]--;
    }
    mapRedrawPending = true;
    forceRedraw = true;
}

void savePlacedSegment() {
    if (segDraftN < 2) {
        showHint(i18n::pick("Add a start and a finish", "Voeg een start en finish toe"));
        return;
    }
    if (!segments::add(segDraft, segDraftN)) {
        showHint(i18n::pick("Could not save that segment", "Traject opslaan mislukt"));
        return;
    }
    segPlacing = false;
    segMadeN = 0;
    segDraftN = 0;
    segPlacePrev = -1;
    char msg[48];
    snprintf(msg, sizeof(msg), i18n::pick("Segment %s", "Traject %s"), segments::selectedName());
    showHint(msg);
    mapRedrawPending = true;
    forceRedraw = true;
}

void addSegmentPoint(int sx, int sy) {
    if (!growInts(segDraft, segDraftCap, segDraftN + 1)) {
        showHint(i18n::pick("Could not save that point", "Punt opslaan mislukt"));
        return;
    }
    double lat, lon;
    float mpp;
    if (!fingerOnMap(sx, sy, lat, lon, mpp)) {
        showHint(i18n::pick("No map to mark", "Geen kaart om op te markeren"));
        return;
    }
    float radius = fmaxf(16.f, 48.f * mpp);
    int hit = -1;
    float bestD = radius;
    for (int i = 0; i < targets::count(); i++) {
        const targets::Target* t = targets::get(i);
        if (!t) continue;
        float d = targets::metresBetween(lat, lon, t->lat, t->lon);
        if (d <= bestD) {
            bestD = d;
            hit = i;
        }
    }
    if (hit < 0) {
        if (!targets::add(lat, lon)) {
            showHint(i18n::pick("Could not save that point", "Punt opslaan mislukt"));
            return;
        }
        hit = targets::selected();
        if (hit < 0 || !growInts(segMade, segMadeCap, segMadeN + 1)) {
            if (hit >= 0) targets::remove(hit);
            showHint(i18n::pick("Could not save that point", "Punt opslaan mislukt"));
            return;
        }
        segMade[segMadeN++] = hit;
    } else if (draftOrder(hit) >= 0) {
        showHint(i18n::pick("Already in this segment", "Al in dit traject"));
        return;
    }
    segDraft[segDraftN++] = hit;
    if (segDraftN >= 2) {
        float len = segments::lengthAlong(segDraft, segDraftN);
        char msg[40];
        snprintf(msg, sizeof(msg), i18n::pick("%d points, %d m", "%d punten, %d m"), segDraftN, len < 0 ? 0 : (int)lroundf(len));
        showHint(msg);
    } else {
        showHint(i18n::pick("Tap the next point", "Tik op het volgende punt"));
    }
    mapRedrawPending = true;
    forceRedraw = true;
}

void drawSegments() {
    if (segRename >= 0) {
        uint32_t pass = 0;
        for (const char* p = osk::text(); *p; ++p) pass = pass * 33 + (uint8_t)*p;
        char ekey[24];
        snprintf(ekey, sizeof(ekey), "R|%d|%lu", segRename, (unsigned long)pass);
        static char eshown[24];
        if (!forceRedraw && strcmp(eshown, ekey) == 0) return;
        strlcpy(eshown, ekey, sizeof(eshown));
        M5Canvas& c = wifiC;
        c.fillSprite(th->bg);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        const segments::Segment* s = segments::get(segRename);
        char title[56];
        snprintf(title, sizeof(title), i18n::pick("Rename %s", "Hernoem %s"), s ? s->name : "");
        c.setClipRect(24, 0, W - 48, 56);
        c.drawString(title, 24, 28);
        c.clearClipRect();
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::draw(c, 48, pal);
        fb::push(c, 0, BAR_H);
        return;
    }
    if (segCopy >= 0) {
        const segments::Segment* s = segments::get(segCopy);
        if (!s) {
            segCopy = -1;
        } else {
            static int shown = -2;
            if (!forceRedraw && shown == segCopy) return;
            shown = segCopy;
            M5Canvas& c = wifiC;
            c.fillSprite(th->bg);
            c.setTextSize(1);
            c.setFont(&fonts::FreeSansBold18pt7b);
            c.setTextDatum(middle_left);
            c.setTextColor(th->fg);
            char title[56];
            snprintf(title, sizeof(title), i18n::pick("Copy %s", "Kopieer %s"), s->name);
            c.setClipRect(24, 0, W - 48, 64);
            c.drawString(title, 24, 36);
            c.clearClipRect();
            c.setFont(&fonts::FreeSansBold12pt7b);
            c.setTextColor(th->label);
            c.drawString(i18n::pick("Same order keeps this start and finish.",
                                    "Zelfde volgorde behoudt deze start en finish."), 24, 120);
            c.drawString(i18n::pick("Opposite runs the course back the other way.",
                                    "Omgekeerd roeit het traject de andere kant op."), 24, 156);
            auto choice = [&](int x, const char* label) {
                c.fillSmoothRoundRect(x, 220, 460, 88, 16, th->btn);
                press::outline(c, x, 220, 460, 88, 16);
                c.setTextDatum(middle_center);
                c.setFont(&fonts::FreeSansBold18pt7b);
                c.setTextColor(th->btnText);
                c.drawString(label, x + 230, 264);
            };
            int sameX = (W - 460 * 2 - 24) / 2;
            choice(sameX, i18n::pick("SAME ORDER", "ZELFDE VOLGORDE"));
            choice(sameX + 460 + 24, i18n::pick("OPPOSITE", "OMGEKEERD"));
            fb::push(c, 0, BAR_H);
            return;
        }
    }

    if (segConfirm >= 0 && millis() > segConfirmUntil) segConfirm = -1;
    if (segScroll > segMaxScroll()) segScroll = segMaxScroll();
    static char key[1024];
    int pos = snprintf(key, sizeof(key), "%c|%d|%d|%d|%d|", segBuilding ? 'B' : 'L', segScroll,
                       segments::selected(), segDraftN, segConfirm);
    if (segBuilding) {
        float len = segments::lengthAlong(segDraft, segDraftN);
        pos += snprintf(key + pos, sizeof(key) - pos, "%d|", len < 0 ? -1 : (int)lroundf(len));
        for (int i = 0; i < targets::count() && pos < (int)sizeof(key) - 48; i++) {
            const targets::Target* t = targets::get(i);
            pos += snprintf(key + pos, sizeof(key) - pos, "%d:%s;", draftOrder(i), t ? t->name : "");
        }
    } else {
        for (int i = 0; i < segments::count() && pos < (int)sizeof(key) - 56; i++) {
            const segments::Segment* s = segments::get(i);
            float len = segments::length(i);
            pos += snprintf(key + pos, sizeof(key) - pos, "%s,%d;", s ? s->name : "",
                            len < 0 ? -1 : (int)lroundf(len));
        }
    }
    static char shown[1024];
    if (!forceRedraw && strcmp(shown, key) == 0) return;
    strlcpy(shown, key, sizeof(shown));

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    int ax = segActionX();
    if (segBuilding) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        const segments::Segment* editing = segEdit >= 0 ? segments::get(segEdit) : nullptr;
        const char* title = editing ? editing->name : i18n::pick("New segment", "Nieuw traject");
        c.setClipRect(24, 0, ax - 36, 64);
        c.drawString(title, 24, 32);
        c.clearClipRect();
        float len = segments::lengthAlong(segDraft, segDraftN);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(th->label);
        if (len >= 0) {
            char sub[40];
            snprintf(sub, sizeof(sub), i18n::pick("%d m along the points", "%d m langs de punten"), (int)lroundf(len));
            c.drawString(sub, 24, 78);
        } else {
            c.drawString(i18n::pick("Tap in order. First is the start, last is the finish.",
                                    "Tik op volgorde. Eerste is start, laatste is finish."), 24, 78);
        }
        bool ready = segDraftN >= 2;
        c.fillSmoothRoundRect(ax, 12, 150, 52, 12, ready ? th->accent : th->btn);
        c.setTextDatum(middle_center);
        c.setTextColor(ready ? th->bg : th->dim);
        c.drawString(i18n::pick("SAVE", "OPSLAAN"), ax + 75, 38);
        if (ready) press::outline(c, ax, 12, 150, 52, 12);
    } else {
        drawCourseTabs(c, false);
        c.fillSmoothRoundRect(ax, 10, 150, 52, 12, th->btn);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_center);
        c.setTextColor(th->btnText);
        c.drawString(i18n::pick("NEW", "NIEUW"), ax + 75, 36);
        press::outline(c, ax, 10, 150, 52, 12);
    }
    c.drawFastHLine(0, segHead() - 1, W, th->dim);

    auto iconBtn = [&](int x, int ry, icons::Icon icon, bool armed) {
        int y = ry + (SEG_ROW - SEG_ICON) / 2;
        uint16_t fill = armed ? th->warn : th->btn;
        c.fillSmoothRoundRect(x, y, SEG_ICON, SEG_ICON, 16, fill);
        icons::draw(c, icon, x + SEG_ICON / 2, y + SEG_ICON / 2, 36, armed ? TFT_WHITE : th->btnText, fill);
        press::outline(c, x, y, SEG_ICON, SEG_ICON, 16);
    };

    if (segBuilding) {
        int nt = targets::count();
        if (nt == 0) {
            c.setFont(&fonts::FreeSansBold18pt7b);
            c.setTextDatum(middle_left);
            c.setTextColor(th->label);
            c.drawString(i18n::pick("Drop targets on the map first", "Plaats eerst doelen op de kaart"), 24, SEG_BUILD_HEAD + 48);
        }
        for (int i = 0; i < nt; i++) {
            int ry = SEG_BUILD_HEAD + i * SEG_ROW - segScroll;
            if (ry + SEG_ROW <= SEG_BUILD_HEAD || ry >= c.height()) continue;
            const targets::Target* t = targets::get(i);
            if (!t) continue;
            c.drawFastHLine(0, ry + SEG_ROW - 1, W, th->dim);
            int order = draftOrder(i);
            const char* role = "";
            if (order == 0) role = "START";
            else if (order > 0 && order == segDraftN - 1) role = "FINISH";
            else if (order > 0) role = "VIA";
            c.setFont(&fonts::FreeSansBold18pt7b);
            c.setTextDatum(middle_left);
            c.setTextColor(order >= 0 ? th->accent : th->fg);
            if (order >= 0) {
                char num[4];
                snprintf(num, sizeof(num), "%d", order + 1);
                c.drawString(num, 24, ry + SEG_ROW / 2);
            }
            int nameW = W - 160;
            if (c.textWidth(t->name) > nameW - 72) c.setFont(&fonts::FreeSansBold12pt7b);
            c.setClipRect(64, ry, nameW - 64, SEG_ROW);
            c.drawString(t->name, 64, ry + SEG_ROW / 2);
            c.clearClipRect();
            if (role[0]) {
                c.setFont(&fonts::FreeSansBold12pt7b);
                c.setTextDatum(middle_right);
                c.setTextColor(th->label);
                c.drawString(role, W - 24, ry + SEG_ROW / 2);
            }
        }
    } else {
        int ns = segments::count();
        if (ns == 0) {
            c.setFont(&fonts::FreeSansBold18pt7b);
            c.setTextDatum(middle_left);
            c.setTextColor(th->label);
            c.drawString(i18n::pick("No segments yet", "Nog geen trajecten"), 24, SEG_HEAD + 48);
        }
        for (int i = 0; i < ns; i++) {
            int ry = SEG_HEAD + i * SEG_ROW - segScroll;
            if (ry + SEG_ROW <= SEG_HEAD || ry >= c.height()) continue;
            const segments::Segment* s = segments::get(i);
            if (!s) continue;
            c.drawFastHLine(0, ry + SEG_ROW - 1, W, th->dim);
            bool on = i == segments::selected();
            float len = segments::length(i);
            char dist[24] = "--";
            if (len >= 0) snprintf(dist, sizeof(dist), i18n::pick("%d m along", "%d m op route"), (int)lroundf(len));
            int ex = segEditX();
            int cxb = segCopyX();
            c.setFont(&fonts::FreeSansBold18pt7b);
            c.setTextDatum(middle_left);
            int nameW = cxb - 200;
            if (s->name[0] && c.textWidth(s->name) > nameW) c.setFont(&fonts::FreeSansBold12pt7b);
            c.setTextColor(on ? th->accent : th->fg);
            c.setClipRect(16, ry, nameW, SEG_ROW);
            c.drawString(s->name, 24, ry + SEG_ROW / 2);
            c.clearClipRect();
            c.setFont(&fonts::FreeSansBold12pt7b);
            c.setTextDatum(middle_right);
            c.setTextColor(th->label);
            c.drawString(dist, cxb - 12, ry + SEG_ROW / 2);
            iconBtn(cxb, ry, icons::Icon::Copy, false);
            iconBtn(ex, ry, icons::Icon::Route, false);
            iconBtn(segRenameX(), ry, icons::Icon::Pencil, false);
            iconBtn(segDeleteX(), ry, icons::Icon::Trash, i == segConfirm);
        }
    }
    fb::push(c, 0, BAR_H);
}

void onSegmentsTap(int x, int y) {
    int cy = y - BAR_H;
    if (segCopy >= 0) {
        int sameX = (W - 460 * 2 - 24) / 2;
        bool same = x >= sameX && x < sameX + 460 && cy >= 220 && cy < 308;
        bool opp = x >= sameX + 484 && x < sameX + 944 && cy >= 220 && cy < 308;
        if (same || opp) {
            int src = segCopy;
            segCopy = -1;
            if (!segments::duplicate(src, opp)) showHint(i18n::pick("Could not save that segment", "Traject opslaan mislukt"));
            else {
                segScroll = segMaxScroll();
                char msg[48];
                snprintf(msg, sizeof(msg), i18n::pick("Segment %s", "Traject %s"), segments::selectedName());
                showHint(msg);
                mapRedrawPending = true;
            }
        }
        forceRedraw = true;
        return;
    }
    if (segRename >= 0) {
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        osk::Result r = osk::tap(x, cy, W, 48);
        if (r == osk::Result::Save) {
            if (segments::rename(segRename, osk::text())) segRename = -1;
            else showHint(i18n::pick("A segment needs a name", "Geef het traject een naam"));
        } else if (r == osk::Result::Cancel) {
            segRename = -1;
        }
        forceRedraw = true;
        return;
    }
    if (segBuilding) {
        if (cy >= 12 && cy < 64 && x >= segActionX()) {
            if (segDraftN < 2) {
                showHint(i18n::pick("Add a start and a finish", "Voeg een start en finish toe"));
                return;
            }
            bool ok = segEdit >= 0 ? segments::update(segEdit, segDraft, segDraftN)
                                   : segments::add(segDraft, segDraftN);
            if (!ok) {
                showHint(segEdit >= 0 ? i18n::pick("That segment needs two targets", "Kies twee doelen voor dit traject") : i18n::pick("Could not save that segment", "Traject opslaan mislukt"));
                return;
            }
            segBuilding = false;
            segScroll = 0;
            if (segments::selected() >= 0) {
                char msg[48];
                snprintf(msg, sizeof(msg), i18n::pick("Segment %s", "Traject %s"), segments::selectedName());
                showHint(msg);
            }
            mapRedrawPending = true;
            forceRedraw = true;
            return;
        }
        if (cy < SEG_BUILD_HEAD) return;
        int i = (cy - SEG_BUILD_HEAD + segScroll) / SEG_ROW;
        if (!targets::get(i)) return;
        int order = draftOrder(i);
        if (order >= 0) {
            for (int k = order; k < segDraftN - 1; k++) segDraft[k] = segDraft[k + 1];
            segDraftN--;
        } else if (growInts(segDraft, segDraftCap, segDraftN + 1)) {
            segDraft[segDraftN++] = i;
        }
        forceRedraw = true;
        return;
    }
    if (cy >= 10 && cy < 62 && x >= segActionX()) {
        beginPlaceSegment();
        return;
    }
    if (cy < SEG_HEAD) {
        if (courseTabAt(x, cy) == 1) openTargets();
        return;
    }
    int i = (cy - SEG_HEAD + segScroll) / SEG_ROW;
    if (!segments::get(i)) return;
    if (x >= segDeleteX()) {
        if (segConfirm == i && millis() <= segConfirmUntil) {
            segConfirm = -1;
            segments::remove(i);
            if (segScroll > segMaxScroll()) segScroll = segMaxScroll();
            mapRedrawPending = true;
        } else {
            segConfirm = i;
            segConfirmUntil = millis() + 4000;
            showHint(i18n::pick("Tap the red button again to remove it", "Tik nogmaals op rood om te verwijderen"));
        }
        forceRedraw = true;
        return;
    }
    segConfirm = -1;
    if (x >= segRenameX()) {
        const segments::Segment* s = segments::get(i);
        segRename = i;
        osk::start(s ? s->name : "", segments::NAME_LEN - 1);
        forceRedraw = true;
        return;
    }
    if (x >= segEditX()) {
        startSegmentBuilder(i);
        return;
    }
    if (x >= segCopyX()) {
        segCopy = i;
        segConfirm = -1;
        forceRedraw = true;
        return;
    }
    segMapEdit = false;
    segments::select(segments::selected() == i ? -1 : i);
    if (segments::selected() >= 0) {
        char msg[48];
        snprintf(msg, sizeof(msg), i18n::pick("Segment %s", "Traject %s"), segments::selectedName());
        showHint(msg);
    }
    mapRedrawPending = true;
    forceRedraw = true;
}

bool rowingScreen() {
    return screen == Screen::Home || screen == Screen::Map || screen == Screen::Efficiency ||
           screen == Screen::Stroke || screen == Screen::Crew || screen == Screen::Plot;
}

void updateRaceOffer(bool touching) {
    auto g = gps::get();
    if (g.fix && raceStart.skipped >= 0 &&
        !segments::inStartArea(raceStart.skipped, g.lat, g.lon, RaceStart::LEAVE_M))
        raceStart.skipped = -1;

    if (!rowingScreen() || modalOpen() || segPlacing || (screen == Screen::Map && segMapEdit) ||
        raceTiles() || metrics::view().state == metrics::State::Running || !g.fix) {
        raceStart.offer(-1);
        return;
    }
    // Don't change which course a button refers to under the rower's finger.
    if (touching) return;
    raceStart.offer(segments::nearestStart(g.lat, g.lon, RaceStart::OFFER_M));
    if (raceStart.offered >= 0) offerMetres = segments::approachToStart(raceStart.offered, g.lat, g.lon);
}

void armRace() {
    auto g = gps::get();
    // Recheck the displayed segment, not whichever start happens to be closest now.
    float d = g.fix ? segments::approachToStart(raceStart.offered, g.lat, g.lon) : -1;
    if (metrics::view().state == metrics::State::Running || !raceStart.confirm(d, millis())) {
        raceStart.offer(-1);
        showHint(i18n::pick("Start no longer in range", "Start buiten bereik"));
        return;
    }
    segMapEdit = false;
    segments::prepareStart(raceStart.armed);
    if (screen != Screen::Map) setScreen(Screen::Home);
    forceRedraw = true;
}

void dismissRace() {
    race.open = false;
    mapRedrawPending = true;
    forceRedraw = true;
}

void beginRace() {
    pending = {};
    logger::setSessionLabel(segments::selectedName());
    metrics::start();
    race.live = true;
    race.segment = segments::selected();
    strlcpy(race.name, segments::selectedName(), sizeof(race.name));
    race.course = segments::length(race.segment);
    metrics::note("kind", "race");
    metrics::note("segment", race.name);
    char metres[16];
    if (race.course >= 0) {
        snprintf(metres, sizeof(metres), "%.0f", race.course);
        metrics::note("course_m", metres);
    }
    hintUntil = 0;
    forceRedraw = true;
}

void finishRace() {
    metrics::update();
    metrics::View v = metrics::view();
    char buf[24];
    snprintf(buf, sizeof(buf), "%.1f", v.elapsed);
    metrics::note("race_time_s", buf);
    snprintf(buf, sizeof(buf), "%.1f", v.distance);
    metrics::note("race_distance_m", buf);
    int session = v.session;
    metrics::stop();
    v = metrics::view();
    race.live = false;
    race.elapsed = v.elapsed;
    race.distance = v.distance;
    race.avgSplit = v.avgSplit;
    race.avgRate = v.avgRate;
    race.strokes = v.strokes;
    race.avgHr = v.avgHr;
    race.maxHr = v.maxHr;
    if (session >= 0) snprintf(race.saved, sizeof(race.saved), "S%04d", session);
    else snprintf(race.saved, sizeof(race.saved), "%s", i18n::pick("NO CARD", "GEEN SD"));
    if (oarcontrolui::visible()) oarcontrolui::close();
    race.open = true;
    menuOpen = false;
    pending = {};
    forceRedraw = true;
    Serial.printf("[race] finish %s  %.1f s  %.0f m  session %d\n", race.name, race.elapsed, race.distance, session);
}

void drawRaceModal() {
    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    c.setTextDatum(top_left);
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextColor(th->accent);
    c.drawString("RACE", 28, 10);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(th->fg);
    c.setClipRect(28, 34, W - 56, 36);
    c.drawString(race.name[0] ? race.name : i18n::pick("Segment", "Traject"), 28, 34);
    c.clearClipRect();

    c.fillRoundRect(24, 78, W - 48, 132, 18, th->btn);
    c.drawRoundRect(24, 78, W - 48, 132, 18, th->dim);
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextColor(th->label);
    c.drawString(i18n::pick("TIME", "TIJD"), 48, 94);
    char time[16];
    fmtTime(time, sizeof(time), race.elapsed);
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.setTextColor(th->accent);
    c.setTextDatum(middle_left);
    c.drawString(time, 48, 156);

    auto card = [&](int x, int y, const char* label, const char* value, const char* unit) {
        constexpr int cw = 400, ch = 140;
        c.fillRoundRect(x, y, cw, ch, 18, th->btn);
        c.drawRoundRect(x, y, cw, ch, 18, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(top_left);
        c.setTextColor(th->label);
        c.drawString(label, x + 20, y + 16);
        if (unit && unit[0]) {
            c.setTextDatum(top_right);
            int uw = c.textWidth(unit);
            int maxW = cw - 48 - c.textWidth(label);
            if (uw > maxW && maxW > 8) c.setClipRect(x + cw - 20 - maxW, y, maxW + 20, 40);
            c.drawString(unit, x + cw - 20, y + 16);
            c.clearClipRect();
        }
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextDatum(middle_left);
        c.setTextColor(th->fg);
        c.drawString(value, x + 20, y + 88);
    };

    char dist[16], split[16], rate[16], strokes[16], hr[16];
    char distUnit[24] = "m", hrUnit[24] = "bpm";
    snprintf(dist, sizeof(dist), "%d", (int)lroundf(race.distance));
    if (race.course >= 0) snprintf(distUnit, sizeof(distUnit), i18n::pick("course %d m", "traject %d m"), (int)lroundf(race.course));
    fmtSplit(split, sizeof(split), race.avgSplit);
    if (race.avgRate > 0) snprintf(rate, sizeof(rate), "%.1f", race.avgRate);
    else snprintf(rate, sizeof(rate), "--");
    snprintf(strokes, sizeof(strokes), "%d", race.strokes);
    if (race.avgHr > 0) snprintf(hr, sizeof(hr), "%.0f", race.avgHr);
    else snprintf(hr, sizeof(hr), "--");
    if (race.maxHr > 0) snprintf(hrUnit, sizeof(hrUnit), "max %d", race.maxHr);

    constexpr int x0 = 24, x1 = 440, x2 = 856, y0 = 226, y1 = 382;
    card(x0, y0, i18n::pick("DISTANCE", "AFSTAND"), dist, distUnit);
    card(x1, y0, i18n::pick("AVG SPLIT", "GEM SPLIT"), split, "/500m");
    card(x2, y0, i18n::pick("AVG RATE", "GEM TEMPO"), rate, "spm");
    card(x0, y1, i18n::pick("STROKES", "SLAGEN"), strokes, "");
    card(x1, y1, i18n::pick("AVG HR", "GEM HS"), hr, hrUnit);
    card(x2, y1, i18n::pick("SAVED", "OPGESLAGEN"), race.saved, i18n::pick("session", "sessie"));
    fb::push(c, 0, BAR_H);
}

// ---- crew screen and oar seats (experimental oar sensors) -------------------

constexpr float CREW_BAR_MS = 80.0f;  // a full half bar
constexpr int SEATS_HEAD = 80, SEATS_ROW = 60, SEATS_BTN_W = 170;
constexpr int MANAGE_X = 508, MANAGE_W = 206;
constexpr int ZERO_X = 730, AUTO_X = 896, ZERO_W = 150;
constexpr int MODE_Y = 96, SIDE_Y = 192, SIDE_H = 128, OAR_BTN_H = 68;
constexpr int PAIR_X = W - 24 - SEATS_BTN_W;
// Keep CANCEL clear of FORGET if a stick pairs while a finger is on the screen.
constexpr int CANCEL_X = 530;
using oars::SEAT_COLOR;
int oarDetail = -1;
bool allSeats = false;
int oarPairSeat = -1;
oars::Side oarPairSide = oars::Side::Single;

bool boatSetupShown() {
    return screen == Screen::OarSeats && oarBack == Screen::Crew && !allSeats && oarDetail < 0 &&
           !oartestui::visible() && !oarcontrolui::visible();
}

void enterSeatSetup() {
    allSeats = false;
    oarDetail = -1;
    oarsetup::begin(false, [](int seat) {
        allSeats = seat < 0;
        oarDetail = seat;
        press::touch.cancel();
    });
}

void cancelOarPairing() {
    oars::cancelPairing();
    oarPairSeat = -1;
}

bool crewAvailable() {
#if SIM_MODE
    return true;
#else
    return oars::hasSaved();
#endif
}

enum class CrewEntry : uint8_t { Setup, Boats, Sensors };
CrewEntry crewEntry = CrewEntry::Setup;

void openOarSeats() {
    if (screen == Screen::OarSeats) return;
    oarDetail = -1;
    allSeats = false;
    crewEntry = CrewEntry::Setup;
    oarBack = screen;
    setScreen(Screen::OarSeats);
}

void openCrewBoats() {
    openOarSeats();
    crewEntry = CrewEntry::Boats;
    oarsetup::chooseBoat();
    forceRedraw = true;
}

void openCrewSensors() {
    openOarSeats();
    crewEntry = CrewEntry::Sensors;
    allSeats = true;
    forceRedraw = true;
}

void closeOarSeats() {
    if (oarcontrolui::visible()) {
        oarcontrolui::back();
        forceRedraw = true;
        return;
    }
    if (oartestui::visible()) {
        forceRedraw = true;
        if (oartestui::back()) return;
        oartestui::close();
        if (oarDetail >= 0) return;
    }
    if (oarDetail >= 0) {
        cancelOarPairing();
        oarDetail = -1;
        pending = {};
        forceRedraw = true;
        return;
    }
    if (oarBack == Screen::Crew && crewEntry == CrewEntry::Boats) {
        if (oarsetup::choosingBoat()) {
            setScreen(Screen::Crew);
            return;
        }
        if (oarsetup::back()) {
            press::touch.cancel();
            forceRedraw = true;
            return;
        }
        setScreen(Screen::Crew);
        return;
    }
    if (oarBack == Screen::Crew && crewEntry == CrewEntry::Sensors && allSeats) {
        allSeats = false;
        setScreen(Screen::Crew);
        return;
    }
    if (oarBack == Screen::Crew && (allSeats || oarsetup::back())) {
        allSeats = false;
        press::touch.cancel();
        forceRedraw = true;
        return;
    }
    setScreen(oarBack == Screen::OarSeats ? Screen::Settings : oarBack);
}

oars::Side oarSide(const oars::SeatView& seat, int row) {
    if (!seat.sculling) return oars::Side::Single;
    return row == 0 ? oars::Side::Port : oars::Side::Starboard;
}

const oars::SensorView& oarSensor(const oars::SeatView& seat, oars::Side side) {
    if (side == oars::Side::Port) return seat.port;
    if (side == oars::Side::Starboard) return seat.starboard;
    return seat;
}

bool lowOarBattery(const oars::SensorView& s) {
    return s.online && s.battery >= 0 && s.battery <= 25;
}

uint16_t oarStatusColor(const oars::SensorView& s) {
    if (!s.paired) return th->label;
    if (!s.online) return th->warn;
    if (lowOarBattery(s)) return s.battery <= 10 ? th->warn : th->caution;
    return th->ok;
}

uint16_t spreadColor(float ms) { return ms <= 25 ? th->ok : ms <= 50 ? th->caution : th->warn; }
uint16_t offsetColor(float ms) { return spreadColor(fabsf(ms)); }

// ---- Main-screen tiles that draw a picture: stroke analysis and oars --------
//
// Both fill the whole tile (640 x 232 big, 320 x 100 small) with as little text as possible.

// The stroke graph of the Stroke screen. Big: acceleration over the stroke with the phase bands, the boat's speed
// below it and a time scale. Small: the acceleration only. The header has the drive and recovery time.
void drawStrokeTile(M5Canvas& c, bool big, float rate) {
    const anatomy::Summary& s = anatomy::summary(rate);
    const int w = c.width(), h = c.height();
    c.fillSprite(th->bg);
    c.drawRoundRect(4, 4, w - 8, h - 8, 14, th->dim);
    c.setTextSize(1);
    c.setFont(big ? &fonts::FreeSansBold12pt7b : &fonts::FreeSansBold9pt7b);
    c.setTextColor(th->label);
    c.setTextDatum(top_left);
    c.drawString(i18n::tr(i18n::StrokeTitle), 18, big ? 12 : 10);
    if (!s.have) {
        c.setFont(big ? &fonts::FreeSans12pt7b : &fonts::FreeSans9pt7b);
        c.setTextDatum(middle_center);
        c.drawString(i18n::tr(big ? i18n::StrokeWaitPhases : i18n::StrokeWaiting), w / 2, h / 2 + (big ? 14 : 8));
        return;
    }

    // Header: legend and times.
    char t[32];
    snprintf(t, sizeof(t), "%.1f / %.1f s", s.driveS, s.recS);
    c.setTextDatum(top_right);
    c.setTextColor(th->fg);
    c.drawString(t, w - 18, big ? 12 : 10);
    if (big) {
        int lx = w - 18 - c.textWidth(t) - 24;
        c.setFont(&fonts::FreeSans9pt7b);
        c.setTextDatum(top_right);
        const char* legend[2] = {i18n::tr(i18n::LegNow), i18n::tr(i18n::LegRef)};
        const uint16_t legendColor[2] = {th->accent, th->label};
        for (int i = 0; i < 2; i++) {
            if (i == 1 && !s.haveRef) continue;
            c.setTextColor(legendColor[i]);
            c.drawString(legend[i], lx, 16);
            lx -= c.textWidth(legend[i]) + 14;
        }
    }

    const int L = big ? 18 : 14, R = w - (big ? 18 : 14);
    const int aT = big ? 42 : 34, aB = big ? 146 : h - 14;
    const int sT = 154, sB = 198;
    const int bandB = big ? sB : aB;
    const float tLeft = -anatomy::PREROLL_S;
    const float tRight = fmaxf(0.8f, s.driveS + s.recS);
    auto X = [&](float tm) { return L + (int)lroundf((tm - tLeft) / (tRight - tLeft) * (R - L)); };

    float aLo = 0, aHi = 0;
    auto acc = [&](float g) { aLo = fminf(aLo, g); aHi = fmaxf(aHi, g); };
    for (int i = 0; i < anatomy::PREROLL_N; i++) acc(s.preroll[i]);
    for (int i = 0; i < anatomy::BINS; i++) acc(s.accel[i]);
    if (s.haveRef) {
        for (int i = 0; i < anatomy::PREROLL_N; i++) acc(s.refPreroll[i]);
        for (int i = 0; i < anatomy::BINS; i++) acc(s.refAccel[i]);
    }
    float aPad = 0.10f * (aHi - aLo) + 0.04f;
    aLo -= aPad;
    aHi += aPad;
    auto Ya = [&](float g) { return (int)lroundf(aB - (g - aLo) / (aHi - aLo) * (aB - aT)); };

    float vLo = 1e9f, vHi = -1e9f;
    if (big) {
        for (int i = 0; i < anatomy::PREROLL_N + anatomy::BINS; i++) {
            vLo = fminf(vLo, s.speed[i]);
            vHi = fmaxf(vHi, s.speed[i]);
        }
        for (int i = 0; i < s.gpsN; i++) {
            vLo = fminf(vLo, s.gpsV[i]);
            vHi = fmaxf(vHi, s.gpsV[i]);
        }
        if (vHi < vLo) vLo = -0.4f, vHi = 0.4f;
        float vPad = 0.12f * (vHi - vLo) + 0.05f;
        vLo -= vPad;
        vHi += vPad;
    }
    auto Yv = [&](float v) { return (int)lroundf(sB - (v - vLo) / (vHi - vLo) * (sB - sT)); };

    // Phase bands, as on the Stroke screen; named when they are wide enough.
    if (s.now.valid) {
        const float edge[7] = {fminf(s.bounds.catch0, 0.0f), 0.0f, s.bounds.catch1, s.bounds.finish,
                                s.bounds.finishEnd, s.bounds.approach, s.bounds.interval};
        const int phase[6] = {4, 0, 1, 2, 3, 4};
        const char* name[5] = {i18n::tr(i18n::PhaseCatch), i18n::tr(i18n::PhaseDrive), i18n::tr(i18n::PhaseFinish),
                                i18n::tr(i18n::PhaseRun), i18n::tr(i18n::PhaseApproach)};
        c.setFont(&fonts::FreeSans9pt7b);
        c.setTextDatum(top_center);
        c.setTextColor(th->fg);
        for (int p = 0; p < 6; p++) {
            float u0 = fmaxf(tLeft, edge[p]), u1 = fminf(tRight, edge[p + 1]);
            if (u1 - u0 < 0.02f) continue;
            int x0 = X(u0), x1 = X(u1);
            c.fillRect(x0, aT, x1 - x0, bandB - aT, strokeBand(phase[p]));
            if (big && p > 0 && x1 - x0 > c.textWidth(name[phase[p]]) + 6) c.drawString(name[phase[p]], (x0 + x1) / 2, aT + 2);
        }
    }

    c.drawFastHLine(L, Ya(0), R - L, th->label);
    if (big) {
        c.drawFastHLine(L, Yv(vLo), R - L, th->dim);
        c.drawFastHLine(L, Yv(vHi), R - L, th->dim);
    }
    c.drawFastVLine(X(0), aT, bandB - aT, th->ok);
    c.drawFastVLine(X(s.driveS), aT, bandB - aT, TFT_CYAN);

    auto trace = [&](const float* preroll, const float* accel, const float* speed, uint16_t color) {
        int px = -1, py = -1;
        for (int i = 0; i < anatomy::PREROLL_N + anatomy::BINS; i++) {
            float tm = i < anatomy::PREROLL_N ? anatomy::prerollTime(i)
                                               : anatomy::binTime(i - anatomy::PREROLL_N, s.driveS, s.recS);
            float val = speed ? speed[i] : (i < anatomy::PREROLL_N ? preroll[i] : accel[i - anatomy::PREROLL_N]);
            int x = X(tm), y = speed ? Yv(val) : Ya(val);
            if (px >= 0) {
                c.drawLine(px, py, x, y, color);
                if (color == th->accent) c.drawLine(px, py + 1, x, y + 1, color);
            }
            px = x;
            py = y;
        }
    };
    c.setClipRect(L, aT, R - L + 1, aB - aT + 1);
    if (s.haveRef) trace(s.refPreroll, s.refAccel, nullptr, th->label);
    trace(s.preroll, s.accel, nullptr, th->accent);
    c.clearClipRect();
    if (big) {
        c.setClipRect(L, sT, R - L + 1, sB - sT + 1);
        trace(nullptr, nullptr, s.speed, th->accent);
        for (int i = 0; i < s.gpsN; i++) {
            int x = X(s.gpsT[i]);
            if (x >= L && x <= R) c.fillCircle(x, Yv(s.gpsV[i]), 3, th->fg);
        }
        c.clearClipRect();

        c.setFont(&fonts::FreeSans9pt7b);
        c.setTextDatum(top_center);
        c.setTextColor(th->label);
        for (float tick = 0; tick <= tRight + 0.01f; tick += 0.5f) {
            int x = X(tick);
            c.drawFastVLine(x, sB, 4, th->dim);
            snprintf(t, sizeof(t), "%.1f", tick);
            c.drawString(t, x, sB + 5);
        }
    }
}

// The seat colour dot with its number. `ring` marks the reference seat; a small red or orange dot marks a low stick
// battery.
void drawSeatDot(M5Canvas& c, int x, int y, int r, int seat, bool online, bool ring, int battery) {
    c.fillCircle(x, y, r, online ? SEAT_COLOR[seat] : th->dim);
    if (ring) c.drawCircle(x, y, r + 3, th->fg);
    c.setFont(r >= 12 ? &fonts::FreeSansBold12pt7b : &fonts::FreeSansBold9pt7b);
    c.setTextDatum(middle_center);
    c.setTextColor(TFT_BLACK);
    char n[4];
    snprintf(n, sizeof(n), "%d", seat + 1);
    c.drawString(n, x, y);
    if (online && battery >= 0 && battery <= 25)
        c.fillCircle(x + r - 1, y - r + 1, 4, battery <= 10 ? th->warn : th->caution);
}

// Look down the boat from above: bow up, positive angle towards the stern on BOTH
// sides. Only reflect the horizontal component of a port oar, never its angle.
void drawOarFan(M5Canvas& c, const oars::View& v, int top, int height) {
    bool split = false;
    for (const auto& seat : v.seat) {
        if (seat.paired && seat.sculling) split = true;
    }
    const int px = split ? 62 : 18;
    const int py = top + height / 2;
    const int radius = split ? 46 : height / 2 - 2;
    const float rad = 3.14159265f / 180.0f;
    const int axis = min(radius, height / 2);
    c.drawFastVLine(px, py - axis, 2 * axis, th->dim);
    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextColor(th->label);
    if (split) {
        c.setTextDatum(top_left);
        c.drawString(i18n::pick("P", "B"), 16, top);
        c.setTextDatum(top_right);
        c.drawString("S", px + radius, top);
    }
    for (int dir = split ? -1 : 1; dir <= 1; dir += 2) {
        int lastX = 0, lastY = 0;
        for (int a = -70; a <= 70; a += 5) {
            int ex = px + dir * (int)(radius * cosf(a * rad)), ey = py + (int)(radius * sinf(a * rad));
            if (a > -70) c.drawLine(lastX, lastY, ex, ey, th->dim);
            lastX = ex;
            lastY = ey;
        }
    }

    // Space the ends by paired seat, not by online sensor. A dropout must not
    // move the other oars. Draw the longest first so it cannot cover a number.
    int row = 0;
    for (int i = oars::MAX_SEATS - 1; i >= 0; --i) {
        const auto& seat = v.seat[i];
        if (!seat.paired) continue;
        int len = radius * (50 + i * 6) / 100;
        if (split) len = radius - 4 - row * 20 / max(1, v.paired - 1);
        ++row;
        for (int k = 0; k < (seat.sculling ? 2 : 1); ++k) {
            auto side = oarSide(seat, k);
            const auto& s = oarSensor(seat, side);
            if (!s.paired || !s.online) continue;
            float r = fmaxf(-70.0f, fminf(70.0f, s.fanDeg)) * rad;
            int ex = px + (side == oars::Side::Port ? -1 : 1) * (int)(len * cosf(r));
            int ey = py + (int)(len * sinf(r));
            c.drawWideLine(px, py, ex, ey, i == v.ref ? 4 : 2, SEAT_COLOR[i]);
            if (split && v.paired > 2) {
                c.fillCircle(ex, ey, 4, SEAT_COLOR[i]);
                continue;
            }
            c.fillCircle(ex, ey, 8, SEAT_COLOR[i]);
            char n[4];
            snprintf(n, sizeof(n), "%d", i + 1);
            c.setFont(&fonts::FreeSansBold9pt7b);
            c.setTextDatum(middle_center);
            c.setTextColor(TFT_BLACK);
            c.drawString(n, ex, ey);
        }
    }
    c.fillCircle(px, py, 5, th->fg);
}

// Oars: on the left the oars as seen from above (live angle), on the right a row per seat with how late its
// catch and finish are compared with the stroke seat, plus the arc. Small: two lines of dots, one for the catch and one
// for the finish, each dot a seat at its offset.
void drawOarsTile(M5Canvas& c, bool big, const oars::View& v) {
    const int w = c.width(), h = c.height();
    c.fillSprite(th->bg);
    c.drawRoundRect(4, 4, w - 8, h - 8, 14, th->dim);
    c.setTextSize(1);
    const int headY = big ? 12 : 10;
    c.setFont(big ? &fonts::FreeSansBold12pt7b : &fonts::FreeSansBold9pt7b);
    c.setTextColor(th->label);
    c.setTextDatum(top_left);
    c.drawString(i18n::tr(i18n::OarsTile), 18, headY);
    if (v.paired == 0) {
        c.setFont(big ? &fonts::FreeSans12pt7b : &fonts::FreeSans9pt7b);
        c.setTextDatum(middle_center);
        c.drawString(i18n::tr(i18n::OarsNone), w / 2, h / 2 + (big ? 14 : 8));
        return;
    }

    char t[48];
    snprintf(t, sizeof(t), i18n::pick("%d/%d sensors", "%d/%d sensoren"), v.sensorsOnline, v.sensors);
    c.setTextDatum(top_right);
    c.setTextColor(v.sensorsOnline == v.sensors ? th->ok : th->warn);
    c.drawString(t, w - 18, headY);
    int rightEdge = w - 18 - c.textWidth(t) - 22;
    if (big && v.hasSpread) {
        // "catch 12   finish 20 ms", each number in the colour of its spread.
        char b[16];
        snprintf(b, sizeof(b), "%.0f ms", v.finishSpreadMs);
        c.setTextColor(spreadColor(v.finishSpreadMs));
        c.drawString(b, rightEdge, headY);
        rightEdge -= c.textWidth(b) + 8;
        snprintf(b, sizeof(b), "%s ", i18n::tr(i18n::LegFinish));
        c.setTextColor(th->label);
        c.drawString(b, rightEdge, headY);
        rightEdge -= c.textWidth(b) + 26;
        snprintf(b, sizeof(b), "%.0f", v.catchSpreadMs);
        c.setTextColor(spreadColor(v.catchSpreadMs));
        c.drawString(b, rightEdge, headY);
        rightEdge -= c.textWidth(b) + 8;
        snprintf(b, sizeof(b), "%s ", i18n::tr(i18n::LegCatch));
        c.setTextColor(th->label);
        c.drawString(b, rightEdge, headY);
    }

    if (!big) {
        // Dots on a line: centre = the stroke seat, left = early, right = late.
        const int lineL = 78, lineR = w - 22, cx = (lineL + lineR) / 2;
        const char* tag[2] = {i18n::tr(i18n::LegCatch), i18n::tr(i18n::LegFinish)};
        c.setFont(&fonts::FreeSans9pt7b);
        for (int row = 0; row < 2; row++) {
            int y = row == 0 ? 52 : 78;
            c.setTextDatum(middle_left);
            c.setTextColor(th->label);
            c.drawString(tag[row], 18, y);
            c.drawFastHLine(lineL, y, lineR - lineL, th->dim);
            for (int ms : {-(int)CREW_BAR_MS, 0, (int)CREW_BAR_MS}) {
                int x = cx + ms * (lineR - lineL) / 2 / (int)CREW_BAR_MS;
                c.drawFastVLine(x, y - (ms ? 5 : 8), ms ? 10 : 16, ms ? th->dim : th->label);
            }
            for (int i = 0; i < oars::MAX_SEATS; i++) {
                const oars::SeatView& s = v.seat[i];
                if (!s.paired || !s.online) continue;
                bool ref = i == v.ref;
                if (!ref && !s.avgHasOffset) continue;
                float ms = ref ? 0.0f : (row == 0 ? s.avgCatchOffsetMs : s.avgFinishOffsetMs);
                ms = fmaxf(-CREW_BAR_MS, fminf(CREW_BAR_MS, ms));
                int x = cx + (int)lroundf(ms * (lineR - lineL) / 2 / CREW_BAR_MS);
                c.fillCircle(x, y, 7, SEAT_COLOR[i]);
                if (ref) c.drawCircle(x, y, 9, th->fg);
            }
        }
        return;
    }

    // Column titles.
    const int dotX = 143, catchX = 178, finishX = 392, barW = 112, arcX = w - 18;
    const int titleY = 42;
    c.setFont(&fonts::FreeSans9pt7b);
    c.setTextColor(th->label);
    c.setTextDatum(top_center);
    c.drawString(i18n::tr(i18n::PhaseCatch), catchX + barW / 2, titleY);
    c.drawString(i18n::tr(i18n::PhaseFinish), finishX + barW / 2, titleY);
    c.setTextDatum(top_right);
    c.drawString(i18n::tr(i18n::CrewColArc), arcX, titleY);

    const int rowsTop = 64, rowsBottom = h - 10;
    const int avail = rowsBottom - rowsTop;

    drawOarFan(c, v, rowsTop, avail);

    // One row per paired seat, the stroke seat (highest number) on top.
    int rowH = min(40, avail / max(1, v.paired));
    int barH = min(14, rowH - 8);
    int row = 0;
    for (int i = oars::MAX_SEATS - 1; i >= 0; i--) {
        const oars::SeatView& s = v.seat[i];
        if (!s.paired) continue;
        int ry = rowsTop + row * rowH;
        row++;
        int mid = ry + rowH / 2;
        bool on = s.online, ref = i == v.ref;
        drawSeatDot(c, dotX, mid, min(14, rowH / 2 - 3), i, on, ref, s.sculling ? -1 : s.battery);
        if (s.sculling) {
            c.setFont(&fonts::FreeSansBold9pt7b);
            c.setTextColor(oarStatusColor(s.port));
            c.drawString(i18n::pick("P", "B"), dotX - 24, mid);
            c.setTextColor(oarStatusColor(s.starboard));
            c.drawString("S", dotX + 24, mid);
        }
        if (!on) {
            c.setFont(&fonts::FreeSans9pt7b);
            c.setTextColor(th->dim);
            c.setTextDatum(middle_left);
            c.drawString(i18n::tr(i18n::CrewOffline), catchX, mid);
            continue;
        }
        bool have = s.avgN > 0 && (s.avgHasOffset || ref);
        float offs[2] = {ref ? 0.0f : s.avgCatchOffsetMs, ref ? 0.0f : s.avgFinishOffsetMs};
        const int barX[2] = {catchX, finishX};
        for (int k = 0; k < 2; k++) {
            int cx = barX[k] + barW / 2;
            c.fillRect(barX[k], mid - barH / 2, barW, barH, th->btn);
            if (have) {
                float cl = fmaxf(-CREW_BAR_MS, fminf(CREW_BAR_MS, offs[k]));
                int len = (int)(fabsf(cl) / CREW_BAR_MS * (barW / 2 - 2));
                if (len > 0) c.fillRect(cl >= 0 ? cx : cx - len, mid - barH / 2, len, barH, offsetColor(offs[k]));
            }
            c.drawFastVLine(cx, mid - barH / 2 - 2, barH + 4, th->label);
            if (have && !ref) {
                snprintf(t, sizeof(t), "%+.0f ms", offs[k]);
                c.setFont(&fonts::FreeSans9pt7b);
                c.setTextColor(offsetColor(offs[k]));
                c.setTextDatum(middle_left);
                c.drawString(t, barX[k] + barW + 6, mid);
            }
        }
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextColor(th->fg);
        c.setTextDatum(middle_right);
        if (s.avgN > 0) {
            snprintf(t, sizeof(t), "%.0f", s.avgArcDeg);
            c.drawString(t, arcX, mid);
        } else {
            c.drawString("--", arcX, mid);
        }
    }
}

// The fan can move or lose a side without changing the logical seat at all.
uint32_t oarDisplayKey(const oars::View& v, bool fan) {
    uint32_t h = 2166136261u;
    auto mix = [&](int32_t x) { h = (h ^ (uint32_t)x) * 16777619u; };
    mix(v.ref);
    mix(v.sensorsOnline);
    mix(v.sensors);
    mix(v.lineUp);
    mix(v.hasSpread);
    mix((int32_t)lroundf(v.catchSpreadMs));
    mix((int32_t)lroundf(v.finishSpreadMs));
    for (int i = 0; i < oars::MAX_SEATS; i++) {
        const oars::SeatView& s = v.seat[i];
        mix(s.paired * 4 + s.online * 2 + s.avgHasOffset);
        if (!s.paired) continue;
        mix(s.sculling);
        mix(s.fallback);
        if (fan) {
            for (int k = 0; k < (s.sculling ? 2 : 1); ++k) {
                const auto& sensor = oarSensor(s, oarSide(s, k));
                mix(sensor.id);
                mix(sensor.paired * 2 + sensor.online);
                mix(sensor.battery);
                if (sensor.online) {
                    mix((int32_t)lroundf(sensor.fanDeg));
                    // A blade can feather at a stationary release.
                    if (screen == Screen::Crew) mix(crewlive::rollKey(sensor.featherDeg));
                }
            }
        }
        mix(s.avgN);
        mix((int32_t)lroundf(s.avgCatchOffsetMs));
        mix((int32_t)lroundf(s.avgFinishOffsetMs));
        mix((int32_t)lroundf(s.avgArcDeg));
        mix((int32_t)lroundf(s.avgDriveS * 10));
        mix((int32_t)lroundf(s.avgRecoveryS * 10));
    }
    return h;
}

// Redraws a picture tile when what it shows changed.
void drawGraphSlot(int slot, int x, int y, bool big, TileMetric m, const metrics::View& v) {
    char key[64];
    M5Canvas& c = big ? bigC : smallC;
    if (m == TileMetric::StrokeGraph) {
        snprintf(key, sizeof(key), "G%d|%u|%d", big, (unsigned)anatomy::version(), (int)lroundf(v.rate));
        if (!changed(tileCache[slot], key)) return;
        drawStrokeTile(c, big, v.rate);
    } else {
        oars::View o = oars::view();
        snprintf(key, sizeof(key), "O%d|%u|%d", big, (unsigned)oarDisplayKey(o, big), (int)th->bg);
        if (!changed(tileCache[slot], key)) return;
        drawOarsTile(c, big, o);
    }
    fb::push(c, x, y);
}

void drawCrewControls(M5Canvas& c, const crewlive::Layout& rig, bool align, uint16_t ink) {
    using namespace crewlive;
    constexpr int y = BUTTON_Y + BUTTON_H / 2;
    const metrics::View live = metrics::view();
    const bool session = live.state == metrics::State::Running;
    c.setFont(&fonts::FreeSansBold12pt7b);
    for (auto side : {oars::Side::Port, oars::Side::Starboard}) {
        int x = CX + rig.direction(side) * (rig.timing ? 317 : 430);
        c.setTextColor(TFT_WHITE);
        if (!session) {
            c.fillSmoothRoundRect(x - 88, 14, 176, 48, 12, oarsetup::sideColor(side, ink));
            c.setFont(&fonts::FreeSansBold12pt7b);
            c.drawString(i18n::tr(side == oars::Side::Port ? i18n::CrewPort : i18n::CrewStarboard), x, 38);
            continue;
        }
        char value[16];
        const char* unit;
        if (side == oars::Side::Port) {
            fmtSplit(value, sizeof(value), live.split);
            unit = "/500";
        } else if (live.rate > 0) {
            snprintf(value, sizeof(value), "%d", (int)lroundf(live.rate));
            unit = "spm";
        } else {
            snprintf(value, sizeof(value), "--");
            unit = "spm";
        }
        // 18 pt bold at 1.7x is 70% larger, for reading the live values from a distance.
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1.7f);
        int vw = c.textWidth(value);
        c.setTextSize(1);
        c.setFont(&fonts::FreeSansBold18pt7b);
        int uw = c.textWidth(unit);
        int bw = vw + uw + 28;
        if (bw < 210) bw = 210;
        int left = x - bw / 2;
        if (rig.timing) {
            if (left < 236) left = 236;
            if (left + bw > 1044) left = 1044 - bw;
        } else {
            if (left < 8) left = 8;
            if (left + bw > 1272) left = 1272 - bw;
        }
        c.fillSmoothRoundRect(left, 4, bw, 78, 14, oarsetup::sideColor(side, ink));
        int textLeft = left + (bw - vw - 8 - uw) / 2;
        c.setTextColor(TFT_WHITE);
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextSize(1.7f);
        c.setTextDatum(middle_left);
        c.drawString(value, textLeft, 44);
        c.setTextSize(1);
        c.drawString(unit, textLeft + vw + 8, 48);
        c.setTextDatum(middle_center);
    }
    for (int x : {FLIP_X, ALIGN_X}) {
        c.fillSmoothRoundRect(x, BUTTON_Y, BUTTON_W, BUTTON_H, 14, th->btn);
        press::outline(c, x, BUTTON_Y, BUTTON_W, BUTTON_H, 14);
    }
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextSize(1);
    c.setTextColor(th->fg);
    c.drawString(i18n::tr(rig.stern > 0 ? i18n::CrewBowUp : i18n::CrewSternUp), FLIP_X+126, y);
    for (int sign : {-1, 1}) {
        int x = FLIP_X + 29 + sign * 8;
        c.drawWideLine(x, y-11, x, y+11, 2, ink);
        c.fillTriangle(x-8, y+sign*6, x+8, y+sign*6, x, y+sign*16, ink);
    }
    c.drawString(i18n::tr(i18n::CrewAlign), ALIGN_X+83, y);
    c.fillSmoothRoundRect(ALIGN_X+160, y-14, 46, 28, 14, align ? ink : th->label);
    c.fillCircle(ALIGN_X+(align ? 192 : 174), y, 10, th->bg);
}

void drawCrewTiming(M5Canvas& c, const crewlive::Layout& rig, const oars::View& v, bool finish) {
    const int x = finish ? W-116 : 116;
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(th->fg);
    c.drawString(i18n::tr(finish ? i18n::PhaseFinish : i18n::PhaseCatch), x, 25);
    c.setFont(&fonts::FreeSans12pt7b);
    c.setTextColor(th->label);
    c.drawString(i18n::tr(i18n::CrewEarly), x-66, 62);
    c.drawString(i18n::tr(i18n::CrewLate), x+66, 62);
    c.drawFastVLine(finish ? W-232 : 231, 10, CONTENT_H-20, th->dim);
    for (int i = 0; i < rig.count; ++i) {
        const auto& seat = v.seat[i];
        if (!seat.paired) continue;
        int y = rig.y(i);
        c.drawWideLine(x-88, y, x+88, y, 3, th->dim);
        c.fillRect(x-2, y-18, 4, 36, th->label);
        if (!seat.online || v.ref < 0 || !seat.avgN) continue;
        if (i == v.ref) {
            c.fillCircle(x, y, 15, th->fg);
            c.fillCircle(x, y, 9, th->bg);
        } else if (seat.avgHasOffset) {
            float ms = finish ? seat.avgFinishOffsetMs : seat.avgCatchOffsetMs;
            int dx = lroundf(88 * fmaxf(-1, fminf(1, ms / CREW_BAR_MS)));
            c.fillCircle(x+dx, y, 16, offsetColor(ms));
        }
    }
}

void drawCrewOar(M5Canvas& c, const crewlive::Layout& rig, bool sculling, int roll, int x, int y, float ux, float uy,
                 uint16_t shaft, uint16_t color) {
    using namespace crewlive;
    // All distances along the rotating shaft are fixed, including the grip
    // beyond the centreline. The seat label is underneath the oar.
    const int flip = ux < 0 ? -rig.stern : rig.stern;
    struct Point { int x, y; };
    auto point = [&](float along, float across) -> Point {
        return {x+(int)lroundf(ux*along - uy*flip*across),
                y+(int)lroundf(uy*along + ux*flip*across)};
    };
    const int scale = rig.bladeScale();
    Point handle = point(-rig.inboard(), 0), grip = point(-rig.inboard() * (sculling ? 0.78f : 0.65f), 0);
    Point neck = point(rig.length() - BLADE[1].back*scale, 0);
    // M5GFX takes a radius, not a pixel diameter.
    const float radius = rig.compact() ? 2.0f : 2.5f;
    c.drawWideLine(handle.x, handle.y, neck.x, neck.y, radius, shaft);
    c.drawWideLine(handle.x, handle.y, grip.x, grip.y, radius+1.5f, shaft);

    const bool known = roll != UNKNOWN_ROLL;
    const float face = bladeFace(roll);
    Point a{}, b{};
    bool first = true;
    for (const auto& section : BLADE) {
        float along = rig.length() - section.back*scale;
        const auto edges = projectBlade(section, scale, face);
        Point p = point(along, edges.bow), q = point(along, edges.stern);
        if (!known) {
            // No roll measurement yet: outline the blade without implying
            // that it is already feathered or square.
            if (first) c.drawWideLine(p.x, p.y, q.x, q.y, 1.2f, color);
            else {
                c.drawWideLine(a.x, a.y, p.x, p.y, 1.2f, color);
                c.drawWideLine(b.x, b.y, q.x, q.y, 1.2f, color);
            }
        } else if (!first) {
            c.fillTriangle(a.x, a.y, b.x, b.y, p.x, p.y, color);
            c.fillTriangle(b.x, b.y, q.x, q.y, p.x, p.y, color);
        }
        first = false;
        a = p;
        b = q;
    }
}

void drawLiveOar(M5Canvas& c, const crewlive::Layout& rig, int i, oars::Side side,
                 const oars::SensorView& sensor, const rowing::ShellColors& shell) {
    using namespace crewlive;
    const auto blade = rig.blade(i, side);
    const int dir = rig.direction(blade), x = CX + dir*rig.lock(), y = rig.y(i);
    const uint16_t color = oarsetup::sideColor(blade, shell.shaft);
    rig.hull().rigger(c, x, y, rig.pitch()/4, sensor.online ? shell.rail : th->dim);
    if (!sensor.online) {
        c.fillCircle(x, y, 6, th->dim);
        c.fillCircle(x, y, 3, th->bg);
        if (sensor.paired) {
            c.setFont(&fonts::FreeSansBold12pt7b);
            c.setTextColor(th->label);
            c.drawString(i18n::tr(i18n::CrewOffline), CX+dir*322, y);
        }
        return;
    }

    const auto axis = rig.axis(blade, sensor.fanDeg);
    drawCrewOar(c, rig, side != oars::Side::Single, rollKey(sensor.featherDeg),
                x, y, axis.x, axis.y, shell.shaft, color);
    c.fillCircle(x, y, 5, shell.shaft);
    if (lowOarBattery(sensor)) {
        int bx = CX+dir*362;
        c.drawRoundRect(bx-12, y-7, 24, 14, 3, th->fg);
        c.fillRect(bx+12, y-3, 3, 6, th->fg);
        c.fillRect(bx-10, y-5, 6, 10, oarStatusColor(sensor));
    }
}

void drawCrewShell(M5Canvas& c, const crewlive::Layout& rig, const oars::View& v, const rowing::ShellColors& shell) {
    using namespace crewlive;
    const auto hull = rig.hull();
    hull.draw(c, shell);
    c.setFont(rig.compact() ? &fonts::FreeSansBold12pt7b : &fonts::FreeSansBold18pt7b);
    c.setTextDatum(middle_center);
    for (int i = 0; i < rig.count; ++i) {
        int y = rig.y(i);
        if (i) hull.divider(c, (rig.y(i-1)+y)/2, shell.rail);
        const char number[] = {char('1'+i), '\0'};
        c.setTextColor(v.seat[i].online ? shell.number : shell.inactive);
        c.drawString(number, CX, rig.numberY(i));
        if (v.seat[i].paired) {
            int half = min(35, rig.pitch()/2-1);
            press::outline(c, CX-48, y-half, 96, 2*half, 12);
        }
    }
}

void drawCrew() {
    using namespace crewlive;
    const auto v = oars::view();
    bool bowUp = settings::get().crewBowUp;
    const metrics::View live = metrics::view();
    uint32_t h = oarDisplayKey(v, true) * 16777619u ^ (v.boat*8 + v.custom*4 + v.mirrored*2 + bowUp);
    h = h * 16777619u ^ (uint32_t)live.state;
    h = h * 16777619u ^ (uint32_t)lroundf(live.split * 10);
    h = h * 16777619u ^ (uint32_t)lroundf(live.rate);
    static uint32_t shown = 0;
    if (!forceRedraw && shown == h) return;
    shown = h;

    const Layout rig(v, bowUp);
    const uint16_t ink = th->bg == TFT_BLACK ? press::AQUA : press::INK;
    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    c.setTextDatum(middle_center);
    if (!v.paired) {
        c.setFont(&fonts::FreeSansBold18pt7b);
        c.setTextColor(th->label);
        c.drawString(i18n::tr(i18n::OarsNone), CX, CONTENT_H/2);
        fb::push(c, 0, BAR_H);
        return;
    }
    drawCrewControls(c, rig, v.lineUp, ink);
    if (rig.timing) {
        drawCrewTiming(c, rig, v, false);
        drawCrewTiming(c, rig, v, true);
    }
    const auto& shell = th->bg == TFT_BLACK ? rowing::SHELL_NIGHT : rowing::SHELL_DAY;
    drawCrewShell(c, rig, v, shell);
    for (int i = 0; i < rig.count; ++i) {
        const auto& seat = v.seat[i];
        for (int k = 0; k < (seat.sculling ? 2 : 1); ++k) {
            auto side = oarSide(seat, k);
            drawLiveOar(c, rig, i, side, oarSensor(seat, side), shell);
        }
    }
    fb::push(c, 0, BAR_H);
}

uint32_t zeroTarget(int seat, oars::Side side, uint16_t stick) {
    return ((uint32_t)seat << 18) | ((uint32_t)side << 16) | stick;
}

struct OarButton {
    int x, y, w;

    bool hit(int tx, int ty) const {
        return tx >= x && tx < x + w && ty >= y && ty < y + OAR_BTN_H;
    }

    void draw(M5Canvas& c, const char* text, bool active = false, bool armed = false) const {
        c.fillSmoothRoundRect(x, y, w, OAR_BTN_H, 12, armed ? th->warn : active ? th->accent : th->btn);
        c.setTextColor(armed ? TFT_WHITE : active ? th->bg : th->btnText);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_center);
        c.drawString(text, x + w / 2, y + OAR_BTN_H / 2);
        press::outline(c, x, y, w, OAR_BTN_H, 12);
    }
};

constexpr OarButton SWEEP_BTN{24, MODE_Y, 268}, SCULL_BTN{312, MODE_Y, 240};
constexpr OarButton PORT_BTN{312, MODE_Y, 440}, STARBOARD_BTN{772, MODE_Y, 484};
constexpr OarButton DETAILS_BTN{956, 469, 300};

void oarStatus(char* text, size_t n, const oars::SensorView& s, bool signal) {
    if (!s.paired) snprintf(text, n, "%s", i18n::pick("Not paired", "Niet gekoppeld"));
    else if (!s.online) snprintf(text, n, "%s  OFFLINE", s.idText);
    else {
        char battery[12] = "--";
        if (s.battery >= 0) snprintf(battery, sizeof(battery), "%d%%", s.battery);
        if (signal) snprintf(text, n, "%s   %d dBm   %s", s.idText, s.rssi, battery);
        else snprintf(text, n, "%s  %s", s.idText, battery);
    }
}

void drawSeatList(M5Canvas& c, const oars::View& v) {
    for (int i = 0; i < oars::MAX_SEATS; i++) {
        const oars::SeatView& s = v.seat[i];
        int ry = SEATS_HEAD + i * SEATS_ROW, mid = ry + SEATS_ROW / 2;
        c.drawFastHLine(0, ry + SEATS_ROW - 1, W, th->dim);
        drawSeatDot(c, 46, mid, 18, i, s.paired, false, -1);
        char name[32];
        snprintf(name, sizeof(name), i18n::pick("Seat %d%s", "Plek %d%s"), i + 1,
                 i == 0 ? i18n::pick(" (bow)", " (boeg)") : "");
        c.setTextDatum(middle_left);
        c.setTextColor(s.paired ? th->fg : th->label);
        c.drawString(name, 82, mid);
        c.drawString(s.sculling ? i18n::pick("SCULLING", "SCULLEN") : i18n::pick("SINGLE / SWEEP", "BOORDROEIEN"), 264, mid);
        for (int k = 0; k < (s.sculling ? 2 : 1); ++k) {
            auto side = oarSide(s, k);
            const auto& sensor = oarSensor(s, side);
            char info[48];
            oarStatus(info, sizeof(info), sensor, !s.sculling);
            int x = 498 + k * 326;
            if (s.sculling) {
                c.setTextColor(th->label);
                c.drawString(k == 0 ? i18n::pick("P", "B") : "S", x, mid);
                x += 30;
            }
            c.setTextColor(oarStatusColor(sensor));
            c.drawString(info, x, mid);
        }
        c.fillSmoothRoundRect(1144, ry + 6, 112, SEATS_ROW - 12, 12, th->btn);
        press::outline(c, 1144, ry + 6, 112, SEATS_ROW - 12, 12);
        c.setTextDatum(middle_center);
        c.setTextColor(th->btnText);
        c.drawString(i18n::pick("OPEN", "OPENEN"), 1200, mid);
    }
}

void drawSeatDetail(M5Canvas& c, const oars::View& v, int armedRow) {
    const auto& seat = v.seat[oarDetail];
    char info[96];
    bool pairing = v.pairingSeat >= 0;
    if (pairing) {
        snprintf(info, sizeof(info),
                 i18n::pick("%s: press the button on an unpaired stick. Already paired sticks are ignored.",
                            "%s: druk op de knop van een vrije stick. Gekoppelde sticks worden genegeerd."),
                 oarSideName(v.pairingSide));
        c.setTextColor(th->accent);
        c.setTextDatum(middle_left);
        c.drawString(info, 24, MODE_Y + OAR_BTN_H / 2);
    } else {
        SWEEP_BTN.draw(c, i18n::pick("SINGLE / SWEEP", "BOORDROEIEN"), !seat.sculling);
        if (!seat.sculling && seat.paired) {
            snprintf(info, sizeof(info), i18n::pick("SCULLING: %s ON PORT", "SCULLEN: %s OP BAKBOORD"), seat.idText);
            PORT_BTN.draw(c, info);
            snprintf(info, sizeof(info), i18n::pick("SCULLING: %s ON STARBOARD", "SCULLEN: %s OP STUURBOORD"), seat.idText);
            STARBOARD_BTN.draw(c, info);
        } else {
            SCULL_BTN.draw(c, i18n::pick("SCULLING", "SCULLEN"), seat.sculling);
            if (seat.port.paired && seat.starboard.paired) {
                c.setTextColor(th->label);
                c.setTextDatum(middle_left);
                c.drawString(i18n::pick("Forget one side before switching to sweep.",
                                        "Vergeet eerst een zijde voor je naar boord wisselt."),
                             580, MODE_Y + OAR_BTN_H / 2);
            }
        }
    }

    for (int k = 0; k < (seat.sculling ? 2 : 1); ++k) {
        auto side = oarSide(seat, k);
        const auto& s = oarSensor(seat, side);
        int top = SIDE_Y + k * SIDE_H, mid = top + SIDE_H / 2, by = mid - OAR_BTN_H / 2;
        bool wait = v.pairingSeat == oarDetail && v.pairingSide == side;
        c.drawFastHLine(24, top, W - 48, th->dim);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.setTextDatum(middle_left);
        auto blade = side;
        if (side == oars::Side::Single && v.boat && !v.custom)
            blade = oars::BOATS[v.boat].blade(oarDetail, v.mirrored);
        c.fillSmoothRoundRect(20, mid-24, 166, 48, 10, oarsetup::sideColor(blade, press::INK));
        c.setTextDatum(middle_center);
        c.setTextColor(TFT_WHITE);
        c.drawString(oarSideName(blade), 103, mid);
        c.setTextDatum(middle_left);
        oarStatus(info, sizeof(info), s, true);
        c.setTextColor(wait ? th->accent : oarStatusColor(s));
        c.drawString(wait ? i18n::pick("Waiting for button...", "Wachten op knop...") : info, 196, s.online ? mid - 17 : mid);
        if (s.online) {
            snprintf(info, sizeof(info), "Stick: %s   OpenRowCoach: %s",
                     s.autoZero ? "auto" : s.zeroed ? i18n::pick("manual", "handm") : i18n::pick("not zeroed", "geen nul"),
                     !v.lineUp ? i18n::pick("raw", "ruw") : s.localZero ? i18n::pick("manual", "handm")
                               : s.aligned ? i18n::pick("aligned", "uitgelijnd") : i18n::pick("learning", "leren"));
            c.setFont(&fonts::FreeSans9pt7b);
            c.setTextColor(th->label);
            c.drawString(info, 196, mid + 18);
            if (!pairing) {
                bool armed = k == armedRow;
                OarButton{ZERO_X, by, ZERO_W}.draw(c, armed ? i18n::pick("CONFIRM", "BEVESTIG") : i18n::pick("ZERO", "NUL"),
                                                   v.lineUp && s.localZero, armed);
                OarButton{AUTO_X, by, ZERO_W}.draw(c, "AUTO", v.lineUp && !s.localZero);
            }
        }
        if (s.paired && !pairing) OarButton{MANAGE_X, by, MANAGE_W}.draw(c, i18n::pick("MANAGEMENT", "BEHEER"));
        if (wait) OarButton{CANCEL_X, by, SEATS_BTN_W}.draw(c, i18n::pick("CANCEL", "ANNULEER"), true);
        else if (!pairing) OarButton{PAIR_X, by, SEATS_BTN_W}.draw(c, s.paired ? i18n::pick("FORGET", "VERGEET") : i18n::pick("PAIR", "KOPPEL"));
    }
    c.drawFastHLine(24, SIDE_Y + 2 * SIDE_H, W - 48, th->dim);
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextColor(th->label);
    c.setTextDatum(middle_left);
    if (seat.paired && !pairing) DETAILS_BTN.draw(c,"DETAILS / TEST",true);
    c.setTextDatum(middle_left);
    c.setTextColor(th->label);
    c.setFont(&fonts::FreeSans9pt7b);
    c.drawString(i18n::pick("Tap PAIR, then press the button on the stick for that oar.",
                            "Tik op KOPPEL en druk op de knop van de stick voor die riem."), 24, 482);
    c.setFont(&fonts::FreeSans9pt7b);
    c.drawString(i18n::tr(i18n::CrewZeroHelp), 24, 526);
}

void drawSeats() {
    if (boatSetupShown()) {
        static uint32_t last = 0;
        if (!forceRedraw && millis() - last < 250) return;
        last = millis();
        wifiC.fillSprite(th->bg);
        oarsetup::draw(wifiC, {th->bg, th->fg, th->label, th->bg == TFT_BLACK ? press::AQUA : press::INK,
                              th->dim, th->btn, th->btnText, th->warn, th->ok});
        fb::push(wifiC, 0, BAR_H);
        return;
    }
    if (oartestui::visible()) {
        oartestui::draw(wifiC,{th->bg,th->fg,th->label,th->accent,th->dim,th->btn,th->btnText,th->warn,th->ok});
        fb::push(wifiC,0,BAR_H);
        return;
    }
    oars::View v = oars::view();
    if (oarcontrolui::visible()) {
        oarcontrolui::draw(wifiC, {th->bg,th->fg,th->label,th->accent,th->dim,th->btn,th->btnText,th->warn,th->ok}, v);
        fb::push(wifiC, 0, BAR_H);
        return;
    }
    int armedRow = -1;
    uint32_t h = 2166136261u;
    auto mix = [&](int32_t x) { h = (h ^ (uint32_t)x) * 16777619u; };
    mix(oarDetail);
    mix(v.pairingSeat);
    mix((int)v.pairingSide);
    mix(v.lineUp);
    mix(v.online);
    mix(v.paired);
    mix(v.sensorsOnline);
    mix(v.sensors);
    for (int i = 0; i < oars::MAX_SEATS; ++i) {
        if (oarDetail >= 0 && oarDetail != i) continue;
        const auto& seat = v.seat[i];
        mix(seat.sculling);
        for (int k = 0; k < (seat.sculling ? 2 : 1); ++k) {
            auto side = oarSide(seat, k);
            const auto& s = oarSensor(seat, side);
            mix(s.id);
            mix(s.paired * 2 + s.online);
            mix(s.battery);
            if (oarDetail >= 0 || !seat.sculling) mix(s.rssi / 4);
            if (oarDetail < 0) continue;
            mix(s.zeroed * 8 + s.autoZero * 4 + s.localZero * 2 + s.aligned);
            if (s.online && v.pairingSeat < 0 && pending.armed(Action::Zero, millis(), zeroTarget(i, side, s.id)))
                armedRow = k;
        }
    }
    if (pending.action == Action::Zero && armedRow < 0) pending = {};
    mix(armedRow);
    static uint32_t shown = 0;
    if (!forceRedraw && shown == h) return;
    shown = h;

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextDatum(middle_left);
    c.setTextColor(th->fg);
    char title[80];
    if (oarDetail >= 0)
        snprintf(title, sizeof(title), i18n::pick("SEAT %d%s", "PLEK %d%s"), oarDetail + 1,
                 oarDetail ? "" : i18n::pick(" (BOW)", " (BOEG)"));
    else snprintf(title, sizeof(title), "%s", i18n::pick("OAR SENSORS", "RIEMSENSOREN"));
    c.drawString(title, 24, SEATS_HEAD / 2);
    c.setFont(&fonts::FreeSansBold12pt7b);
    c.setTextDatum(middle_right);
    c.setTextColor(th->label);
    snprintf(title, sizeof(title),
             i18n::pick("Online: %d/%d seats   %d/%d sensors     Limit: %d sensors",
                        "Online: %d/%d plekken   %d/%d sensoren     Max: %d sensoren"),
             v.online, v.paired, v.sensorsOnline, v.sensors, oars::MAX_SENSORS);
    c.drawString(title, W - 24, SEATS_HEAD / 2);
    c.drawFastHLine(0, SEATS_HEAD - 1, W, th->dim);
    if (oarDetail < 0) drawSeatList(c, v);
    else drawSeatDetail(c, v, armedRow);
    fb::push(c, 0, BAR_H);
}

void onSeatsTap(int x, int y, const TapConfirm& previous) {
    int cy = y - BAR_H;
    if (boatSetupShown()) {
        if (oarsetup::tap(x, cy)) closeOarSeats();
        return;
    }
    if (oarcontrolui::visible()) {
        oarcontrolui::tap(x, cy, oars::view());
        return;
    }
    if (oartestui::visible()) {
        oartestui::tap(x,cy);
        return;
    }
    if (cy < SEATS_HEAD) return;
    if (oarDetail < 0) {
        int row = (cy - SEATS_HEAD) / SEATS_ROW;
        if (row < oars::MAX_SEATS) oarDetail = row;
        return;
    }
    oars::View v = oars::view();
    const int i = oarDetail;
    const auto& seat = v.seat[i];
    if (seat.paired && v.pairingSeat < 0 && DETAILS_BTN.hit(x,cy)) {
        oartestui::open(i,seat.sculling);
        return;
    }
    if (cy < SIDE_Y) {
        if (v.pairingSeat >= 0) return;
        oars::Side mode;
        if (seat.sculling && SWEEP_BTN.hit(x, cy)) mode = oars::Side::Single;
        else if (!seat.sculling && (seat.paired ? PORT_BTN : SCULL_BTN).hit(x, cy)) mode = oars::Side::Port;
        else if (!seat.sculling && seat.paired && STARBOARD_BTN.hit(x, cy)) mode = oars::Side::Starboard;
        else return;
        if (seat.port.paired && seat.starboard.paired) showHint(i18n::pick("Forget one side before switching to sweep", "Vergeet eerst een kant voor boordroeien"));
        else if (!oars::setMode(i, mode)) showHint(i18n::pick("Could not save seat mode", "Plek opslaan mislukt"));
        else showHint(mode == oars::Side::Single ? i18n::pick("Single / sweep", "Boordroeien") : i18n::pick("Sculling", "Scullen"));
        return;
    }
    int k = (cy - SIDE_Y) / SIDE_H;
    if (k >= (seat.sculling ? 2 : 1)) return;
    auto side = oarSide(seat, k);
    const auto& s = oarSensor(seat, side);
    int by = SIDE_Y + k * SIDE_H + (SIDE_H - OAR_BTN_H) / 2;
    if (v.pairingSeat >= 0) {
        if (v.pairingSeat == i && v.pairingSide == side && OarButton{CANCEL_X, by, SEATS_BTN_W}.hit(x, cy)) {
            cancelOarPairing();
            showHint(i18n::pick("Pairing cancelled", "Koppelen geannuleerd"));
        }
        return;
    }
    if (s.paired && OarButton{MANAGE_X, by, MANAGE_W}.hit(x, cy)) {
        oarcontrolui::open(i, side, s.id);
        return;
    }
    char msg[48];
    if (OarButton{PAIR_X, by, SEATS_BTN_W}.hit(x, cy)) {
        if (s.paired) {
            oars::forget(i, side);
            bool failed = oarSensor(oars::view().seat[i], side).paired;
            snprintf(msg, sizeof(msg), i18n::pick("Seat %d %s: %s %s", "Plek %d %s: %s %s"), i + 1, oarSideName(side),
                     failed ? i18n::pick("could not forget", "vergeten mislukt") : i18n::pick("forgot", "vergeten"), s.idText);
            showHint(msg);
        } else if (oars::startPairing(i, side)) {
            oarPairSeat = i;
            oarPairSide = side;
        } else {
            showHint(v.sensors >= oars::MAX_SENSORS ? i18n::pick("Sensor limit reached. Forget a stick first.", "Limiet bereikt. Vergeet eerst een stick.")
                                                    : i18n::pick("Cannot pair this oar", "Riem koppelen mislukt"));
        }
        return;
    }
    bool manual = OarButton{ZERO_X, by, ZERO_W}.hit(x, cy);
    if (!manual && !OarButton{AUTO_X, by, ZERO_W}.hit(x, cy)) return;
    if (!s.online) return;
    if (manual && !pending.confirm(previous, Action::Zero, millis(), zeroTarget(i, side, s.id))) return;
    bool ok = oars::calibrateFan(i, manual, side);
    snprintf(msg, sizeof(msg), "%d %s: %s", i + 1, oarSideName(side),
             i18n::tr(!ok ? i18n::CrewStale : manual ? i18n::CrewZeroSet : i18n::CrewRelearn));
    showHint(msg);
}

navigation::Screens screens() {
    return {settings::get().advanced, crewAvailable()};
}

// BACK from the race result and the screens that are not part of the cycle. False when none is open.
bool backFromOverlay() {
    if (race.open) {
        dismissRace();
        return true;
    }
    if (screen == Screen::OarSeats) {
        closeOarSeats();
        return true;
    }
    if (screen == Screen::Gps) {
        closeGps();
        return true;
    }
    if (screen == Screen::Targets) {
        closeTargets();
        return true;
    }
    if (screen == Screen::Segments) {
        closeSegments();
        return true;
    }
    if (screen == Screen::Settings) {
        if (stravaPage != StravaPage::Closed) {
            stravaPage = stravaPage == StravaPage::Confirm ? StravaPage::Details : StravaPage::Closed;
            forceRedraw = true;
            return true;
        }
        setScreen(screens().inCycle(settingsBack) ? settingsBack : Screen::Home);
        return true;
    }
    if (screen == Screen::Maps) {
        setScreen(Screen::Map);
        return true;
    }
    if (screen == Screen::Training) {
        // A stray remote click must not hide the guidance of a running training.
        if (!trainingui::live() && !trainingui::back()) setScreen(Screen::Home);
        return true;
    }
    return false;
}

void nextScreen() {
    if (!backFromOverlay()) setScreen(screens().step(screen, 1));
}

void prevScreen() {
    if (!backFromOverlay()) setScreen(screens().step(screen, -1));
}

// The overview and direct remote shortcuts share the same mode restrictions.
void goToScreen(Screen target) {
    if (!screens().enabled(target)) return;
    if (race.open) dismissRace();
    for (int i = 0; i < 6 && screen == Screen::Targets; i++) closeTargets();
    for (int i = 0; i < 6 && screen == Screen::Segments; i++) closeSegments();
    if (target == Screen::Settings && screen != Screen::Settings) settingsBack = screen;
    setScreen(target);
}

// ---- pull-down overview menu -------------------------------------------------
// Swipe down from the top bar: the current mode's screens and Settings, then quick settings (theme, brightness, the
// heart rate sensor, the Shelly button, restart, power off). Swipe up, the top bar or CLOSE closes it.

constexpr int MENU_SWIPE_PX = 80;
constexpr int MENU_GAP = overview::GAP;
constexpr int MENU_TILE_H = overview::TILE_H;
constexpr int MENU_Q_W = overview::Q_W, MENU_Q_H = overview::Q_H;
constexpr int MENU_STEP_W = overview::STEP_W;  // the - and + areas of the brightness cell
enum MenuCell { MC_THEME = overview::CellTheme, MC_BRIGHT, MC_HR, MC_REMOTE, MC_RESTART, MC_POWER, MC_COUNT };
static_assert(MC_COUNT == overview::CELLS, "the quick cells drawn by overview.h are the ones tapped here");
Cache menuCache;
bool menuSwipe = false;  // the touch in progress is a menu swipe
bool swallowTap = false;  // ... and its release must not count as a tap

void menuTileRect(int k, int count, int& x, int& y, int& width) { overview::tileRect(k, count, x, y, width); }

void menuCellRect(int j, int& x, int& y) { overview::cellRect(j, x, y); }

void openMenu() {
    if (race.open || menuOpen || oarcontrolui::locked()) return;
    menuOpen = true;
    dragging = false;
    dragKind = DragKind::None;
    pending = {};
    forceRedraw = true;
}

void closeMenu() {
    if (!menuOpen) return;
    menuOpen = false;
    pending = {};
    mapRedrawPending = true;
    clearScreen();
}

void drawMenu() {
    const Settings& s = settings::get();
    char hrName[24] = "", remName[24] = "";
    if (hr::hasSaved()) snprintf(hrName, sizeof(hrName), "%s", hr::get().name);
    if (remote::hasSaved()) remote::name(remName, sizeof(remName));
    char key[120];
    snprintf(key, sizeof(key), "menu|%d|%d|%d|%d|%d|%d|%s|%d|%d|%s|%d%d", (int)screen, crewAvailable(), s.dayTheme,
             s.brightness, hr::pairing(), hr::hasSaved(), hrName, remote::pairing(), remote::hasSaved(), remName,
             powerArmed(S_RESTART), powerArmed(S_POWEROFF));
    if (!changed(menuCache, key)) return;

    M5Canvas& c = wifiC;
    c.fillSprite(th->bg);
    c.setTextSize(1);

    Screen tiles[navigation::MAX_TILES];
    int n = screens().menu(tiles);
    overview::drawTiles(c, Palette{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok},
                        tiles, n, screen);

    overview::Quick q = {s.dayTheme != 0, s.brightness * 100 / 255, hr::pairing(), hr::hasSaved(), remote::pairing(),
                         remote::hasSaved(), hrName, remName, powerArmed(S_RESTART), powerArmed(S_POWEROFF)};
    overview::drawQuick(c, Palette{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok}, q);

    fb::push(c, 0, BAR_H);
}

void onMenuTap(int x, int y, const TapConfirm& previous) {
    if (y >= BTN_Y) {
        if (x / BTN_W == 4) closeMenu();
        return;
    }
    if (y < BAR_H) {
        closeMenu();
        return;
    }
    int cy = y - BAR_H;

    Screen tiles[navigation::MAX_TILES];
    int n = screens().menu(tiles);
    for (int k = 0; k < n; k++) {
        int tx, ty, width;
        menuTileRect(k, n, tx, ty, width);
        if (x >= tx && x < tx + width && cy >= ty && cy < ty + MENU_TILE_H) {
            closeMenu();
            goToScreen(tiles[k]);
            return;
        }
    }

    Settings& s = settings::get();
    for (int j = 0; j < MC_COUNT; j++) {
        int qx, qy;
        menuCellRect(j, qx, qy);
        if (x < qx || x >= qx + MENU_Q_W || cy < qy || cy >= qy + MENU_Q_H) continue;
        int row = j == MC_RESTART ? S_RESTART : j == MC_POWER ? S_POWEROFF : -1;
        switch (j) {
            case MC_THEME:
                s.dayTheme = !s.dayTheme;
                settings::save();
                applySettings(true);
                break;
            case MC_BRIGHT:
                if (x < qx + MENU_STEP_W) s.brightness = (uint8_t)max(20, s.brightness - 25);
                else if (x >= qx + MENU_Q_W - MENU_STEP_W) s.brightness = (uint8_t)min(255, s.brightness + 25);
                else return;
                settings::save();
                applySettings(false);
                break;
            case MC_HR:
                if (!hr::pairing()) {
                    if (hr::hasSaved()) hr::forget();
                    else hr::startPairing();
                }
                break;
            case MC_REMOTE:
                if (!remote::pairing()) {
                    if (remote::hasSaved()) remote::forget();
                    else remote::startPairing();
                }
                break;
            case MC_RESTART:
            case MC_POWER:
                if (pending.confirm(previous, powerAction(row), millis())) shutdownDevice(row == S_POWEROFF);
                break;
        }
        forceRedraw = true;
        return;
    }
    closeMenu();  // empty space
}

// The Shelly BLU button: click patterns while rowing.
void handleRemote(remote::Event e) {
    using remote::Event;
    pending = {};
    Serial.printf("[remote] handle %s on screen %d\n", remote::eventName(e), (int)screen);
    if (race.open) {  // the result card first, whatever the pattern
        dismissRace();
        return;
    }
    if (oarcontrolui::locked()) {
        if (e == Event::Single || e == Event::Double) closeOarSeats();
        return;
    }
    if (menuOpen) closeMenu();
    switch (e) {
        case Event::Single: nextScreen(); break;
        case Event::Double: prevScreen(); break;
        case Event::Triple:
            goToScreen(Screen::Home);  // the PIP only shows on Home
            cyclePip();
            {
                const char* const names[] = {i18n::pick("Picture-in-picture off", "Beeld-in-beeld uit"), "Camera", i18n::pick("Map", "Kaart")};
                showHint(names[settings::get().pipMode % 3]);
            }
            break;
        case Event::Long:
            if (metrics::view().state == metrics::State::Running) {
                metrics::stop();
                showHint(i18n::pick("Session stopped", "Sessie gestopt"));
            } else {
                metrics::start();
                showHint(i18n::pick("Session started", "Sessie gestart"));
            }
            break;
        case Event::Hold:  // physical Shelly gesture, independent of touchscreen confirmation
            if (metrics::view().state == metrics::State::Stopped) {
                metrics::reset();
                showHint(i18n::pick("Session reset", "Sessie gewist"));
            } else if (metrics::view().state == metrics::State::Running) {
                showHint(i18n::pick("Stop the session to reset", "Stop eerst de sessie om te wissen"));
            }
            break;
        case Event::DoubleLong: goToScreen(Screen::Home); break;
        case Event::TripleLong: goToScreen(Screen::Stroke); break;
        case Event::None: break;
    }
}

void onWifiButton() {
    if (net::transferring() || mapjob::busy() || cloud::busy()) {
        mapsui::message(i18n::pick("Wait for the Wi-Fi transfer to finish", "Wacht tot de Wi-Fi-overdracht klaar is"));
        return;
    }
    if (net::setupActive()) {
        net::stopSetup();
    } else if (net::connected() || net::state() == net::State::Connecting) {
        net::disconnect();
    } else if (net::hasStoredNetwork()) {
        net::connect(nullptr, nullptr, Serial);
    } else {
        net::startSetup(Serial);
    }
    forceRedraw = true;
}

void showChosenMap() {
    mapFollow = false;
    if (!mapdata::centerLatLon(mapCenterLat, mapCenterLon)) return;
    setScreen(Screen::Map);
    char msg[48];
    snprintf(msg, sizeof(msg), i18n::pick("Map %s", "Kaart %s"), mapdata::current().name);
    showHint(msg);
    mapRedrawPending = true;
}

void onMapsTap(int x, int y, const TapConfirm& previous) {
    if (y < BTN_Y) {
        mapsui::tap(x, y);
        if (mapsui::takeShown()) showChosenMap();
        return;
    }
    switch (x / BTN_W) {
        case 0: mapsui::setView(mapsui::View::Library); break;
        case 1: mapsui::setView(mapsui::View::Draw); break;
        case 2: mapsui::setView(mapsui::View::OnCard); break;
        case 3:
            if (separateWifiSetup() && x % BTN_W >= BTN_W / 2) {
                if (mapjob::busy() || cloud::busy()) mapsui::message(i18n::pick("Wait for the Wi-Fi transfer to finish", "Wacht tot de Wi-Fi-overdracht klaar is"));
                else if (pending.confirm(previous, Action::WifiSetup, millis())) net::startSetup(Serial);
            } else onWifiButton();
            break;
        case 4: nextScreen(); break;
    }
    forceRedraw = true;
}

void cycleLang() {
    Settings& st = settings::get();
    st.lang = (uint8_t)((st.lang + 1) % (uint8_t)Lang::Count);
    i18n::set((Lang)st.lang);
    settings::save();
    showHint(i18n::tr(i18n::LangName));
    forceRedraw = true;
}

void onTap(int x, int y) {
    if (ota::installing()) return;
    if (ota_notes_ui::visible()) {
        auto action = ota_notes_ui::tap(x, y - BAR_H);
        if (action == ota_notes_ui::Action::Install) {
            if (metrics::view().state == metrics::State::Running) {
                showHint(i18n::pick("Stop recording before updating", "Stop de opname voor de update"));
            } else {
                ota::install();
            }
        }
        forceRedraw = true;
        return;
    }
    if (startup::active()) {
        if (startup::wifi()) onWifiTap(x, y);
        else startup::tap(x, y - BAR_H);
        return;
    }
    using metrics::State;
    const TapConfirm previous = pending.take();
    if (race.open) {
        if (y >= BTN_Y && x / BTN_W == 4) dismissRace();
        return;
    }
    if (menuOpen) {
        onMenuTap(x, y, previous);
        return;
    }
    // Keep comparisons and transfers visible. BACK dismisses prompts; the queue
    // has its own cancel button. Session controls return when the operation ends.
    if (oarcontrolui::locked() && (y < BAR_H || y >= BTN_Y)) {
        if (y >= BTN_Y && x / BTN_W == 4) closeOarSeats();
        return;
    }
    // GPS status is the first header icon. Tap it for diagnostics.
    if (y < BAR_H && x >= STATUS_X && x < STATUS_X + STATUS_W) {
        if (screen == Screen::Gps) closeGps();
        else openGps();
        return;
    }
    // The language code in the top right of the coaching panel.
    if ((screen == Screen::Efficiency || screen == Screen::Stroke) && y >= BAR_H && y < BAR_H + 56 &&
        x >= EFF_CHART_W + EFF_PANEL_W - 100) {
        cycleLang();
        return;
    }
    if (screen == Screen::Maps) {
        onMapsTap(x, y, previous);
        return;
    }
    if (screen == Screen::Sessions && y < BTN_Y) {
        sessionsui::tap(x, y);
        forceRedraw = true;
        return;
    }
    if (screen == Screen::Targets && y < BTN_Y) {
        onTargetsTap(x, y);
        forceRedraw = true;
        return;
    }
    if (screen == Screen::Segments && y < BTN_Y) {
        onSegmentsTap(x, y);
        forceRedraw = true;
        return;
    }
    if (screen == Screen::Crew && y >= BAR_H && y < BTN_Y) {
        using namespace crewlive;
        int py = y - BAR_H;
        auto& bowUp = settings::get().crewBowUp;
        if (hitButton(FLIP_X, x, py)) {
            bowUp = !bowUp;
            settings::save();
        } else if (hitButton(ALIGN_X, x, py)) {
            oars::toggleLineUp();
        } else {
            auto seats = oars::view();
            int i = Layout(seats, bowUp).seatAt(seats, x, py);
            if (i >= 0) {
                openOarSeats();
                oartestui::open(i, seats.seat[i].sculling);
            }
        }
        forceRedraw = true;
        return;
    }
    if (screen == Screen::OarSeats && y < BTN_Y) {
        onSeatsTap(x, y, previous);
        forceRedraw = true;
        return;
    }
    if (screen == Screen::Training) {
        if (y < BTN_Y) {
            trainingui::tap(x, y);
            forceRedraw = true;
            return;
        }
        int button = x / BTN_W;
        trainingui::Button b = trainingui::button(button);
        if (!b.enabled) return;
        if (button == 4) {
            if (!trainingui::back()) setScreen(Screen::Home);
            forceRedraw = true;
            return;
        }
        if (b.confirm && !pending.confirm(previous, Action::Stop, millis(), b.id)) return;
        trainingui::buttonTap(button);
        forceRedraw = true;
        return;
    }
    metrics::View v = metrics::view();
    if (editButtonHit(x, y)) {
        if (race.live) return showHint(i18n::pick("Stop the race to edit the course", "Stop de race om het traject te wijzigen"));
        segMapEdit = !segMapEdit;
        showHint(segMapEdit ? i18n::pick("Drag a point to move it", "Versleep een punt om het te verplaatsen") : i18n::pick("Looking at the course", "Traject bekijken"));
        mapRedrawPending = true;
        forceRedraw = true;
        return;
    }
    if (placeButtonHit(x, y, false)) {
        undoSegmentPoint();
        return;
    }
    if (placeButtonHit(x, y, true)) {
        savePlacedSegment();
        return;
    }
    if (y >= BTN_Y) {
        int button = x / BTN_W;
        if (raceStart.offered >= 0 && (button == 1 || button == 2)) {
            if (button == 1) armRace();
            else raceStart.skip();
            forceRedraw = true;
            return;
        }
        if (raceStart.armed >= 0 && button <= 2) {
            if (button == 0) {
                raceStart.skip();
                showHint(i18n::pick("Race cancelled", "Race geannuleerd"));
                forceRedraw = true;
            }
            return;
        }
        switch (x / BTN_W) {
            case 0:
                if (v.state != State::Running) metrics::start();
                else if (pending.confirm(previous, Action::Stop, millis(), v.session)) metrics::stop();
                break;
            case 1:
                if (screen == Screen::Map) {
                    if (v.state != State::Running) setScreen(Screen::Maps);
                } else if (screen == Screen::Crew) {
                    openCrewBoats();
                } else if (screen == Screen::Sessions) {
                    sessionsui::openUpload();
                    forceRedraw = true;
                } else if (screen == Screen::Home && v.state != State::Running) {
                    goToScreen(Screen::Training);
                } else if (training::session::ownsSession()) {
                    showHint(i18n::pick("Training sets the laps itself", "Training zet de rondes zelf"));
                } else metrics::lap();
                break;
            case 2:
                if (screen == Screen::Map) {
                    if (segPlacing) cancelPlaceSegment();
                    openSegments();
                } else if (screen == Screen::Crew) {
                    openOarSeats();
                } else if (screen == Screen::Sessions) {
                    sessionsui::openCleanup();
                    forceRedraw = true;
                } else if (screen == Screen::Home && v.state != State::Stopped) {
                    if (settings::get().advanced && crewAvailable()) goToScreen(Screen::Crew);
                } else if (v.state == State::Stopped && pending.confirm(previous, Action::Reset, millis())) {
                    metrics::reset();
                }
                break;
            case 3:
                if (screen == Screen::Home) cyclePip();
                else if (screen == Screen::Map) cycleOrientation();
                else if (screen == Screen::Sessions) {
                    if (sessionsui::reviewing() || sessionsui::editing()) sessionsui::back();
                    else sessionsui::reload();
                    forceRedraw = true;
                }
                else if (screen == Screen::Efficiency) {
                    if (efficiency::strokeCount() > 0 && pending.confirm(previous, Action::ClearEfficiency, millis())) {
                        efficiency::reset();
                        showHint(i18n::tr(i18n::EfficiencyCleared));
                        forceRedraw = true;
                    }
                } else if (screen == Screen::Stroke && x % BTN_W >= BTN_W / 2) {
                    if (pending.confirm(previous, Action::ClearStroke, millis())) {
                        anatomy::reset();
                        showHint(i18n::tr(i18n::StrokeRefCleared));
                        forceRedraw = true;
                    }
                } else if (screen == Screen::Stroke) {
                    Settings& st = settings::get();
                    st.crew = st.crew == 1 ? 2 : st.crew == 2 ? 4 : st.crew == 4 ? 8 : 1;
                    settings::save();
                    char msg[24];
                    snprintf(msg, sizeof(msg), i18n::tr(i18n::CrewOf), st.crew);
                    showHint(msg);
                    forceRedraw = true;
                } else if (screen == Screen::Crew) {
                    openCrewSensors();
                } else if (screen == Screen::Sessions && (sessionsui::reviewing() || sessionsui::editing())) {
                    sessionsui::back();
                    forceRedraw = true;
                }
                break;
            case 4:
                // Arrows on the screens of the cycle; BACK on the screens outside it.
                if (screens().inCycle(screen) && x % BTN_W < BTN_W / 2) prevScreen();
                else nextScreen();
                break;
        }
        return;
    }
    if (handleMapControlTap(x, y)) return;
    if (segPlacing && screen == Screen::Map && y >= FULL_CAM_Y && y < BTN_Y && !mapControlHit(x, y)) {
        addSegmentPoint(x, y);
        return;
    }
    int tileLeft = 0, tileW = 0;
    int slot = tileSlotAt(x, y, &tileLeft, &tileW);
    if (slot >= 0) {
        cycleTile(slot, x < tileLeft + tileW / 2 ? -1 : 1);
        return;
    }
    if (screen == Screen::Map) return;  // full map: controls and drag, not a tap action
    if (inContentRect(x, y)) togglePipFull();
    if (screen == Screen::Settings) onSettingsTap(x, y, previous);
}

void onHold(int x, int y) {
    pending = {};
    if (modalOpen()) return;
    if (mapFullShown() && y >= FULL_CAM_Y && y < BTN_Y && !mapControlHit(x, y)) {
        if (segPlacing && screen == Screen::Map) addSegmentPoint(x, y);
        else addTargetAt(x, y - FULL_CAM_Y);
    }
}

void applySettings(bool full) {
    const Settings& s = settings::get();
    imu::setParams(s.strokeParams());
    imu::setFusionEnabled(s.fusion);
    logger::setRawEnabled(s.rawLog);
    {
        board::I2CLock lock;
        M5.Display.setBrightness(s.brightness);
    }
    th = s.dayTheme ? &DAY : &NIGHT;
    Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
    mapsui::setColors(pal);
    sessionsui::setColors(pal);
    trainingui::setColors(pal);
    if (full) {
        M5.Display.setRotation(s.flip ? 1 : 3);
        clearScreen();
    }
    updateCamera();
}

bool wifiListShown() {
    return !wifiEditing && (startup::wifi() || (screen == Screen::Settings && settingsTab == TAB_WIFI));
}

void dragStart(int x, int y) {
    pending = {};
    dragKind = DragKind::None;
    if (startup::active() && startup::scrollable()) {
        dragKind = DragKind::Lists;
        startup::dragStart(x, y - BAR_H);
        return;
    }
    if (screen == Screen::Maps) {
        dragKind = DragKind::Lists;
        mapsui::dragStart(x, y);
    } else if (screen == Screen::Sessions) {
        dragKind = DragKind::Lists;
        sessionsui::dragStart(x, y);
    } else if (screen == Screen::Training) {
        dragKind = DragKind::Lists;
        trainingui::dragStart(x, y);
    } else if (wifiListShown() && y >= BAR_H + wifiListTop()) {
        dragKind = DragKind::Wifi;
        wifiDragY = y;
        wifiScroll0 = wifiScroll;
    } else if (screen == Screen::Targets && tgtEdit < 0 && y >= BAR_H + TGT_HEAD) {
        dragKind = DragKind::Targets;
        tgtDragY = y;
        tgtScroll0 = tgtScroll;
    } else if (screen == Screen::Segments && segRename < 0 && y >= BAR_H + segHead()) {
        dragKind = DragKind::Segments;
        segDragY = y;
        segScroll0 = segScroll;
    } else if (mapFullShown() && y >= FULL_CAM_Y && y < BTN_Y && !mapControlHit(x, y)) {
        int wp = waypointUnder(x, y);
        if (wp >= 0) {
            dragKind = DragKind::Waypoint;
            wpDrag = wp;
            wpHoldReady = false;
            wpCaptureThis = false;
            wpSightMoved = false;
            wpBasePending = wpHold != nullptr;
            if (wpBasePending) {
                mapRedrawPending = true;
                lastMap = 0;
            }
            return;
        }
        dragKind = DragKind::Map;
        mapPanX0 = x;
        mapPanY0 = y;
        if (mapFollow) boatLatLon(mapPanLat0, mapPanLon0);
        else {
            mapPanLat0 = mapCenterLat;
            mapPanLon0 = mapCenterLon;
        }
        const Settings& s = settings::get();
        M5Canvas* cv = &mapC;
        int zi = s.mapZoom < cfg::MAP_ZOOM_COUNT ? s.mapZoom : cfg::MAP_ZOOM_DEFAULT;
        mapPanMpp = cfg::MAP_ZOOM_M[zi] / (float)cv->width();
        mapPanOrientation = s.mapOrientation;
        mapPanCourse = gps::get().course;
    }
}
void dragMove(int x, int y) {
    if (dragKind == DragKind::Wifi) {
        int next = wifiScroll0 - (y - wifiDragY);
        if (next < 0) next = 0;
        int cap = wifiMaxScroll();
        wifiScroll = next > cap ? cap : next;
        return;
    }
    if (dragKind == DragKind::Targets) {
        int next = tgtScroll0 - (y - tgtDragY);
        if (next < 0) next = 0;
        int cap = tgtMaxScroll();
        tgtScroll = next > cap ? cap : next;
        return;
    }
    if (dragKind == DragKind::Segments) {
        int next = segScroll0 - (y - segDragY);
        if (next < 0) next = 0;
        int cap = segMaxScroll();
        segScroll = next > cap ? cap : next;
        return;
    }
    if (dragKind == DragKind::Lists) {
        if (startup::active()) startup::dragMove(x, y - BAR_H);
        else if (screen == Screen::Maps) mapsui::dragMove(x, y);
        else if (screen == Screen::Training) trainingui::dragMove(x, y);
        else sessionsui::dragMove(x, y);
        return;
    }
    if (dragKind == DragKind::Waypoint) {
        double lat, lon;
        float mpp;
        if (fingerOnMap(x, y - WP_LIFT_PX, lat, lon, mpp)) {
            targets::move(wpDrag, lat, lon, false);
            if (wpHoldReady) wpSightMoved = true;
            else if (!wpBasePending) {
                mapRedrawPending = true;
                lastMap = 0;
            }
        }
        return;
    }
    if (dragKind != DragKind::Map) return;
    mapFollow = false;
    mapCenterLat = mapPanLat0;
    mapCenterLon = mapPanLon0;
    mapview::panCenter(mapCenterLat, mapCenterLon, (float)(x - mapPanX0), (float)(y - mapPanY0), mapPanMpp,
                       mapPanOrientation, mapPanCourse);
    mapRedrawPending = true;
    lastMap = 0;
}
void dragEnd(int x, int y) {
    if (dragKind == DragKind::Lists) {
        if (startup::active()) startup::dragEnd(x, y - BAR_H);
        else if (screen == Screen::Maps) mapsui::dragEnd(x, y);
        else if (screen == Screen::Training) trainingui::dragEnd(x, y);
        else sessionsui::dragEnd(x, y);
    } else if (dragKind == DragKind::Map) {
        dragMove(x, y);
    } else if (dragKind == DragKind::Waypoint) {
        dragMove(x, y);
        const targets::Target* t = targets::get(wpDrag);
        if (t) targets::move(wpDrag, t->lat, t->lon, true);
        wpDrag = -1;
        wpHoldReady = false;
        wpBasePending = false;
        wpCaptureThis = false;
        wpSightMoved = false;
        mapRedrawPending = true;
        lastMap = 0;
    }
    dragKind = DragKind::None;
}

// Use the same overview gesture for physical touches and USB test swipes.
bool overviewSwipe(int startY, int dx, int dy) {
    if (startup::active() || race.open || abs(dy) <= abs(dx)) return false;
    if (menuOpen && dy < -MENU_SWIPE_PX) closeMenu();
    else if (!menuOpen && !dragging && startY < BAR_H && dy > MENU_SWIPE_PX) openMenu();
    else return false;
    return true;
}

void handleDrag(const m5::touch_detail_t& t) {
    if (race.open || (startup::active() && !wifiListShown() && !startup::scrollable())) return;
    // A swipe down from the top bar opens the overview; a swipe up closes it.
    if (t.isPressed()) {
        if (!menuSwipe && overviewSwipe(t.base_y, t.distanceX(), t.distanceY()))
            menuSwipe = swallowTap = true;
    } else {
        menuSwipe = false;
    }
    if (menuOpen || menuSwipe) return;
    if (t.isPressed() && !dragging && t.base_y < BAR_H) return;  // a swipe from the top bar scrolls nothing
    bool wifiList = wifiListShown();
    bool tgtList = screen == Screen::Targets;
    bool segList = screen == Screen::Segments;
    bool startupScroll = startup::active() && startup::scrollable();
    if (screen != Screen::Maps && screen != Screen::Sessions && screen != Screen::Training && !mapFullShown() &&
        !wifiList && !tgtList && !segList && !startupScroll)
        return;
    if (t.isPressed()) {
        if (!dragging && (abs(t.distanceX()) > 12 || abs(t.distanceY()) > 12)) {
            dragging = true;
            dragStart(t.base_x, t.base_y);
        }
        if (dragging) dragMove(t.x, t.y);
    } else if (dragging) {
        dragging = false;
        dragEnd(t.x, t.y);
    }
}

void updateFeedback(int x, int y, bool down, bool clicked, bool swipe) {
    auto previous = press::touch;
    if (!press::touch.update(millis(), x, y - BAR_H, down, clicked, swipe)) return;
    // Refresh both ends of a fast transition. A footer press should never
    // invalidate a rendered map or the live rowing charts.
    auto invalidate = [](const press::Feedback& point) {
        if (!point.visible || point.x < 0 || point.x >= W || point.y < 0) return;
        if (startup::active()) {
            forceRedraw = true;
        } else if (point.y >= CONTENT_H) {
            btnCache[point.x / BTN_W].text[0] = '\0';
            lastFrame = millis() - cfg::UI_FRAME_MS;
        } else if (menuOpen || screen == Screen::Settings || screen == Screen::Sessions || screen == Screen::Training ||
                   screen == Screen::Maps || screen == Screen::Crew || screen == Screen::OarSeats ||
                   screen == Screen::Segments || screen == Screen::Targets) {
            forceRedraw = true;
        } else if (mapFullShown() && mapControlHit(point.x, point.y + BAR_H)) {
            mapRedrawPending = true;
        }
    };
    invalidate(previous);
    invalidate(press::touch);
}

void touchFeedback(const m5::touch_detail_t& t) {
    bool swipe = dragging || swallowTap || menuSwipe ||
                 (t.isPressed() && (abs(t.distanceX()) > 12 || abs(t.distanceY()) > 12));
    updateFeedback(t.x, t.y, t.isPressed(), t.wasClicked(), swipe);
}

}  // namespace

void splash() {
    const Settings& s = settings::get();
    th = s.dayTheme ? &DAY : &NIGHT;
    M5.Display.setRotation(s.flip ? 1 : 3);
    M5.Display.setBrightness(s.brightness);
    wifiC.setColorDepth(16);
    wifiC.setPsram(true);
    wifiC.createSprite(W, BTN_Y - BAR_H);
    barC.setColorDepth(16);
    barC.setPsram(true);
    barC.createSprite(W, BAR_H);
    startup::splash(wifiC, {th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok});
    drawHeader(nullptr);
}

void begin() {
    Serial.printf("[ui] display %d x %d\n", M5.Display.width(), M5.Display.height());
    M5.Touch.setHoldThresh(cfg::TOUCH_HOLD_MS);

    for (M5Canvas* c : {&bigC, &smallC, &rowC, &plotC, &btnC, &setC, &setTabC, &mapC, &mapPipC, &effC, &effP}) {
        c->setColorDepth(16);
        c->setPsram(true);
    }
    bigC.createSprite(BIG_W, BIG_H);
    smallC.createSprite(SMALL_W, SMALL_H);
    rowC.createSprite(W, ROW_H);
    plotC.createSprite(W, PLOT_H);
    btnC.createSprite(BTN_W, BTN_H);
    setC.createSprite(W, SET_ROW_H);
    setTabC.createSprite(W, SET_TAB_H);
    mapC.createSprite(W, FULL_CAM_H);
    wpHoldBytes = (size_t)mapC.width() * mapC.height() * 2;
    wpHold = (uint8_t*)heap_caps_malloc(wpHoldBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!wpHold) wpHold = (uint8_t*)malloc(wpHoldBytes);
    mapPipC.createSprite(PIP_W, PIP_H);
    effC.createSprite(EFF_CHART_W, EFF_H);
    effP.createSprite(EFF_PANEL_W, EFF_H);

    camera::begin();
    mapview::begin();
    startMapTask();
    mapsui::begin(0, BAR_H, W, BTN_Y - BAR_H);
    sessionsui::begin(0, BAR_H, W, BTN_Y - BAR_H);
    training_history::useSd();
    trainingui::begin(0, BAR_H, W, BTN_Y - BAR_H);
    applySettings(false);
}

void refresh() {
    applySettings(true);
    forceRedraw = true;
}

void tap(int x, int y) {
    updateFeedback(x, y, false, true, false);
    onTap(x, y);
}
void hold(int x, int y) { if (!startup::active()) onHold(x, y); }

void drag(int x0, int y0, int x1, int y1) {
    if (overviewSwipe(y0, x1 - x0, y1 - y0) || modalOpen()) return;
    bool wifiList = wifiListShown();
    if (startup::active() && !wifiList && !startup::scrollable()) return;
    bool tgtList = screen == Screen::Targets;
    bool segList = screen == Screen::Segments;
    bool startupScroll = startup::active() && startup::scrollable();
    if (screen != Screen::Maps && screen != Screen::Sessions && screen != Screen::Training && !mapFullShown() &&
        !wifiList && !tgtList && !segList && !startupScroll)
        return;
    dragStart(x0, y0);
    for (int i = 1; i <= 8; i++) dragMove(x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8);
    dragEnd(x1, y1);
}

void command(char c) {
    if (startup::active()) {
        if (!strchr("NMCVH+-Ggtso", c) || !c) return;
        startup::dismiss();
        if (startup::active()) return;
    }
    if (c == 'G' || c == 'X' || c == 'R' || c == 'L') pending = {};
    if (c >= '1' && c <= '7') {  // simulate the Shelly button: single, double, triple, long, double long, triple long, hold
        remote::inject((remote::Event)(c - '0'));
        return;
    }
    if (race.open) {
        if (c == 'N') dismissRace();
        return;
    }
    if (oarcontrolui::locked()) {
        if (c == 'N') closeOarSeats();
        return;
    }
    if (menuOpen) closeMenu();
    switch (c) {
        case 'N': nextScreen(); break;
        case 'M':
            if (metrics::view().state != metrics::State::Running) setScreen(Screen::Maps);
            break;
        case 'C':
            if (screen == Screen::Home) cyclePip();
            break;
        case 'V':
            if (cameraVisible() || mapOnMain()) togglePipFull();
            break;
        case 'H':
            if (mapFullShown() || mapOnMain()) cycleOrientation();
            break;
        case '+':
            if (mapFullShown() || mapOnMain()) adjustZoom(-1);  // zoom in
            break;
        case '-':
            if (mapFullShown() || mapOnMain()) adjustZoom(+1);  // zoom out
            break;
        case 'G': metrics::start(); break;
        case 'g': openGps(); break;
        case 't': openTargets(); break;
        case 's': openSegments(); break;
        case 'o': openOarSeats(); break;
        case 'X': metrics::stop(); break;
        case 'L': metrics::lap(); break;
        case 'R': metrics::reset(); break;
    }
}

void loop() {
    static bool otaWriteScreen = false;
    if (ota::writing()) {
        if (!otaWriteScreen) {
            otaWriteScreen = true;
            // Retain the last header frame without redrawing or polling during flash writes.
            M5.Display.fillRect(0, BAR_H, W, H - BAR_H, th->bg);
            M5.Display.setFont(&fonts::FreeSansBold24pt7b);
            M5.Display.setTextSize(1);
            M5.Display.setTextDatum(middle_center);
            M5.Display.setTextColor(th->fg, th->bg);
            M5.Display.drawString(i18n::pick("Writing firmware", "Firmware schrijven"), W / 2, H / 2 - 28);
            M5.Display.setFont(&fonts::FreeSansBold18pt7b);
            M5.Display.setTextColor(th->label, th->bg);
            M5.Display.drawString(i18n::pick("Do not power off. OpenRowCoach will restart shortly.", "Laat het apparaat aan. OpenRowCoach start zo opnieuw op."), W / 2, H / 2 + 34);
        }
        return;
    }
    if (otaWriteScreen) {
        otaWriteScreen = false;
        M5.Display.fillRect(0, BAR_H, W, H - BAR_H, th->bg);
        forceRedraw = true;
    }

    // The header and OTA battery check also need samples during startup.
    static bool batteryKnown = false;
    if (millis() - lastBattery > (batteryKnown ? 5000 : 500) || lastBattery == 0) {
        lastBattery = millis();
        // OpenRowCoach uses a 2S pack, so this is the pack voltage in millivolts. With no
        // pack on USB the node collapses near 0 V and also sits on the charger
        // rail, and the percentage clamps to 0 and 100 in turn.
        int packMv;
        {
            board::I2CLock lock;
            packMv = M5.Power.getBatteryVoltage();
        }
        static int presentRun = 0;
        static bool usbOnly = false;
        if (packMv < 5500) {
            presentRun = 0;
            usbOnly = true;
        } else if (packMv >= 6000 && packMv <= 8800) {
            presentRun++;
            // A missing pack also rests on the 8.4 V rail between collapses.
            // A mid-range voltage is a pack; the rail has to hold.
            int need = (usbOnly && packMv >= 8100) ? 6 : 2;
            if (presentRun >= need) usbOnly = false;
        } else {
            presentRun = 0;
        }
        if (usbOnly) {
            metrics::setBattery(-2);
        } else if (presentRun >= 2) {
            int cell = packMv / 2;
            int level = (int)lroundf((cell - 3300) * 100.0f / (4150 - 3350));
            if (level < 0) level = 0;
            if (level > 100) level = 100;
            metrics::setBattery(level);
        }
        static int batMode = 0;
        int mode = usbOnly ? 1 : (presentRun >= 2 ? 2 : 0);
        batteryKnown = mode != 0;
        if (mode && mode != batMode) {
            Serial.printf("[bat] %s (%d mV)\n", mode == 1 ? "USB" : "pack", packMv);
            batMode = mode;
        }
    }

    static bool starting = true, pickingWifi = false;
    if (starting) {
        if (startup::active()) {
            remote::Event event;
            while (remote::popEvent(event)) {
                if (event == remote::Event::Long) {
                    startup::dismiss();
                    if (!startup::active()) handleRemote(event);
                }
            }
            auto touch = M5.Touch.getDetail();
            if (startup::active()) {
                handleDrag(touch);
                touchFeedback(touch);
                if (touch.wasClicked() && !dragging) onTap(touch.x, touch.y);
                startup::update(touch.isPressed());
            }
        }
        if (pickingWifi != startup::wifi()) {
            pickingWifi = startup::wifi();
            if (pickingWifi) enterWifiTab();
            else leaveWifiTab();
            forceRedraw = true;
        }
        if (startup::active()) {
            if (forceRedraw || millis() - lastFrame >= cfg::UI_FRAME_MS) {
                lastFrame = millis();
                const auto v = metrics::view();
                drawHeader(&v);
            }
            if (pickingWifi) drawWifi();
            else startup::draw(forceRedraw);
            forceRedraw = false;
            return;
        }
        starting = false;
        clearScreen();
        updateCamera();
        ota_notes_ui::showInstalled();
        return;  // don't replay the last setup tap on the rowing screen
    }
    static bool wasPairing = false;
    bool pairingNow = hr::pairing();
    if (wasPairing && !pairingNow) {
        char text[48];
        if (hr::pairFound()) snprintf(text, sizeof(text), i18n::pick("Heart rate: %s", "Hartslag: %s"), hr::get().name);
        else if (hr::hasSaved()) snprintf(text, sizeof(text), "%s", i18n::pick("No new sensor - kept saved sensor", "Geen nieuwe sensor - huidige behouden"));
        else snprintf(text, sizeof(text), "%s", i18n::pick("No heart rate sensor found", "Geen hartslagsensor gevonden"));
        showHint(text);
    }
    wasPairing = pairingNow;

    static bool wasRemotePairing = false;
    bool remotePairing = remote::pairing();
    if (wasRemotePairing && !remotePairing) {
        char text[48], n[24];
        if (remote::hasSaved()) snprintf(text, sizeof(text), i18n::pick("Button paired: %s", "Knop gekoppeld: %s"), remote::name(n, sizeof(n)));
        else snprintf(text, sizeof(text), "%s", i18n::pick("No button press heard", "Geen knopdruk ontvangen"));
        showHint(text);
    }
    wasRemotePairing = remotePairing;

    // Remember the actual target even for a pairing that completes between UI frames.
    if (oarPairSeat >= 0 && oars::pairingSeat() < 0) {
        oars::View ov = oars::view();
        const auto& sensor = oarSensor(ov.seat[oarPairSeat], oarPairSide);
        char text[48];
        snprintf(text, sizeof(text), i18n::pick("Seat %d %s: %s", "Plek %d %s: %s"), oarPairSeat + 1, oarSideName(oarPairSide),
                 sensor.paired ? sensor.idText : i18n::pick("no new stick heard", "geen nieuwe stick gevonden"));
        showHint(text);
        oarPairSeat = -1;
    }

    remote::Event re;
    while (remote::popEvent(re)) handleRemote(re);

    auto t = M5.Touch.getDetail();
    handleDrag(t);
    touchFeedback(t);
    if (swallowTap) {
        if (!t.isPressed()) swallowTap = false;  // the release of a menu swipe is not a tap
    } else if (t.wasClicked() && !dragging) onTap(t.x, t.y);
    else if (t.wasHold() && !dragging) onHold(t.x, t.y);

    // A finished download: rescan the card and show the new map.
    if (mapjob::takeCompleted()) {
        char path[48];
        mapjob::pathFor(mapjob::status().name, path, sizeof(path));
        mapdata::begin();
        mapdata::show(path);
        forceRedraw = true;
    }

    // Keep the loaded map area in sync with position, and record the track.
    if (millis() - lastMapScan > 1000 && !sessionsui::reviewing()) {
        lastMapScan = millis();
        gps::Snapshot g = gps::get();
        mapdata::update(g.lat, g.lon, g.fix);
        if (g.lat != 0 || g.lon != 0) segments::track(g.lat, g.lon);
    }
    track::update();

    if (!modalOpen()) drawCamera();
    drawMapContent();
    if (!modalOpen() && screen == Screen::Maps) mapsui::draw(forceRedraw);
    if (!modalOpen() && screen == Screen::Sessions) sessionsui::draw(forceRedraw);
    if (!modalOpen() && screen == Screen::Training) trainingui::draw(forceRedraw);

    // Selection alone still updates the navigation tiles. Only a fresh,
    // confirmed approach can turn that crossing into a race.
    {
        gps::Snapshot g = gps::get();
        bool pos = g.lat != 0 || g.lon != 0;
        bool armed = raceStart.armed >= 0;
        bool crossed = !race.live && segments::selected() >= 0 && pos &&
                       segments::pollStart(g.lat, g.lon, g.speed, g.course, g.distance, armed && g.fix);
        if (armed) {
            bool eligible = g.fix && pos && rowingScreen() && !segMapEdit && !segPlacing && !race.open &&
                            metrics::view().state != metrics::State::Running &&
                            segments::inStartArea(raceStart.armed, g.lat, g.lon, RaceStart::LEAVE_M);
            if (raceStart.consume(segments::selected(), eligible, crossed, millis())) beginRace();
            else if (raceStart.armed < 0) {
                showHint(i18n::pick("Race disarmed", "Autostart uit"));
                forceRedraw = true;
            }
        }
        if (race.live && segments::selected() == race.segment && pos &&
            metrics::view().state == metrics::State::Running &&
            segments::pollFinish(g.lat, g.lon, g.speed, g.course, g.distance, g.fix))
            finishRace();
        if (race.live && metrics::view().state != metrics::State::Running) {
            race.live = false;
            forceRedraw = true;
        }
    }

    if (boatSetupShown() && !modalOpen()) oarsetup::update(t.isPressed());
    if (oartestui::visible()) oartestui::update();
    if (millis() - lastFrame < cfg::UI_FRAME_MS && !forceRedraw) return;
    lastFrame = millis();

    metrics::View v = metrics::view();
    updateRaceOffer(t.isPressed());
    drawTopBar(v);
    if (!modalOpen()) {
        switch (screen) {
            case Screen::Home: drawMain(v); break;
            case Screen::Map: drawTopTiles(v); break;
            case Screen::Efficiency: drawEfficiency(v); break;
            case Screen::Stroke: drawStroke(v); break;
            case Screen::Crew: drawCrew(); break;
            case Screen::OarSeats: drawSeats(); break;
            case Screen::Plot: drawPlot(v); break;
            case Screen::Settings: drawSettings(); break;
            case Screen::Sessions:
            case Screen::Training:
            case Screen::Maps: break;
            case Screen::Gps: drawGps(); break;
            case Screen::Targets: drawTargets(); break;
            case Screen::Segments: drawSegments(); break;
        }
    }
    if (ota_notes_ui::visible()) {
        Palette pal{th->bg, th->fg, th->label, th->accent, th->dim, th->btn, th->btnText, th->warn, th->ok};
        ota_notes_ui::draw(wifiC, pal);
        fb::push(wifiC, 0, BAR_H);
        return;
    }
    drawButtons(v);
    if (menuOpen) drawMenu();
    if (race.open) drawRaceModal();
    forceRedraw = false;
}

}  // namespace ui
