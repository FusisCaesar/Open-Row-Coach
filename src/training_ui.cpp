#include "training_ui.h"

#include <M5Unified.h>
#include <math.h>
#include <string.h>
#include <time.h>

#include <algorithm>

#include "display_fb.h"
#include "i18n.h"
#include "icons.h"
#include "keyboard.h"
#include "metrics.h"
#include "press_feedback.h"
#include "training_format.h"
#include "training_history.h"
#include "training_presets.h"
#include "training_session.h"
#include "training_store.h"
#include "training_tabs.h"

namespace trainingui {
namespace {

using namespace training;
namespace store = training_store;

constexpr int HEADER_H = 52;
constexpr int TAB_H = 68;
constexpr uint32_t FRAME_MS = 100;
constexpr uint32_t CONFIRM_STOP_ID = 0x54524E31;
constexpr uint32_t RECENT_RESULT_MS = 6000;

int X0, Y0, W, H;
M5Canvas cv(&M5.Display);
Palette c;
bool dirty = true;
uint32_t lastDraw = 0;

const lgfx::IFont* const F24 = &fonts::FreeSansBold24pt7b;
const lgfx::IFont* const F18B = &fonts::FreeSansBold18pt7b;
const lgfx::IFont* const F12B = &fonts::FreeSansBold12pt7b;
const lgfx::IFont* const F12 = &fonts::FreeSans12pt7b;
const lgfx::IFont* const F9 = &fonts::FreeSans9pt7b;

struct Rect {
    int x, y, w, h;
    bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// ---- state -----------------------------------------------------------------

enum class V : uint8_t { Menu, Preview, EditProgram, EditStep, EditGroup, Pick, Live, Results, Saved };
V view = V::Menu;
V previewFrom = V::Menu;

Program work;               // program being edited or previewed
int workSlot = -1;          // saved slot of `work`, -1 when it is not saved yet
bool workDirty = false;
Exercise lib;               // library exercise being edited
int libSlot = -1;
bool editLib = false;       // EditStep edits `lib`, not a step of `work`
bool libDirty = false;
int stepIdx = 0;            // step under EditStep
int selStep = -1, selGroup = 0;  // selection in the program editor (a step, or a group header)
int groupIdx = 1;           // group under EditGroup

bool naming = false;
enum class NameFor : uint8_t { Program, Step, Library } nameFor = NameFor::Program;

char msg[96] = "";
uint32_t msgUntil = 0;
uint32_t discardUntil = 0;

int scroll = 0, scrollStart = 0, dragY0 = 0, contentH = 0;
int topY = HEADER_H;  // top of the scrolling area: below the tab bar on tabbed screens
int menuTab = tabs::MenuPrograms;
int editTab = tabs::EditLength;
bool dragging = false;
int confirmKind = -1, confirmIdx = -1;
uint32_t confirmUntil = 0;

// History tab: the newest saved trainings, read from the SD card when the tab opens.
constexpr int MAX_HIST = 40;
constexpr int CONFIRM_HISTORY = 100;
training_history::Summary hist[MAX_HIST];
int histCount = 0;
bool histLoaded = false;
const training_history::Record* saved = nullptr;  // the training shown on V::Saved

// Live screens.
int seenResult = -1;
uint32_t resultSeenAt = 0;

void message(const char* text) {
    strlcpy(msg, text, sizeof(msg));
    msgUntil = millis() + 4000;
    dirty = true;
}

// ---- hit regions, registered by the drawing code ---------------------------

enum class Act : uint8_t {
    None, NewProgram, NewExercise, OpenProgram, OpenPresetProgram, EditProgram, DeleteProgram, CopyPresetProgram,
    OpenExercise, OpenPresetExercise, EditExercise, DeleteExercise, CopyPresetExercise, LeadIn, SelStep, SelGroup,
    Rename, StepEdit, StepUp, StepDown, StepCopy, StepDelete, GroupEdit, PickNew, PickLib, PickPreset, SetType,
    SetPMetric, SetSMetric, Adjust, SaveToLibrary, Tab, OpenHistory, DeleteHistory,
};
struct Hit {
    Rect r;
    Act act;
    int i, j;
};
constexpr int MAX_HITS = 120;
Hit hits[MAX_HITS];
int hitCount = 0;

void addHit(Rect r, Act act, int i = 0, int j = 0) {
    int top = topY;
    if (r.y + r.h > top && r.y < top) {
        r.h -= top - r.y;
        r.y = top;
    }
    if (r.y + r.h > H) r.h = H - r.y;
    if (r.h <= 0 || r.w <= 0 || hitCount >= MAX_HITS) return;
    hits[hitCount++] = {r, act, i, j};
}

// ---- words -----------------------------------------------------------------

const char* strokesWord() { return i18n::pick("strokes", "slagen"); }

const char* metricName(Metric m) {
    switch (m) {
        case Metric::Split500: return "SPLIT";
        case Metric::Rate: return i18n::pick("RATE", "TEMPO");
        case Metric::MetresPerStroke: return i18n::pick("M / STROKE", "M / SLAG");
        case Metric::HeartRate: return i18n::pick("HEART RATE", "HARTSLAG");
        default: return i18n::pick("OFF", "UIT");
    }
}

const char* typeName(LengthType t) {
    switch (t) {
        case LengthType::Metres: return i18n::pick("METRES", "METERS");
        case LengthType::Strokes: return i18n::pick("STROKES", "SLAGEN");
        case LengthType::Seconds: return i18n::pick("TIME", "TIJD");
        default: return "";
    }
}

const char* cueText(fmt::Cue cue) {
    switch (cue) {
        case fmt::Cue::InRange: return i18n::pick("HOLD IT", "HOUD VAST");
        case fmt::Cue::SpeedUp: return i18n::pick("SPEED UP", "SNELLER");
        case fmt::Cue::EaseOff: return i18n::pick("EASE OFF", "RUSTIGER");
        case fmt::Cue::RaiseRate: return i18n::pick("RATE UP", "TEMPO OMHOOG");
        case fmt::Cue::LowerRate: return i18n::pick("RATE DOWN", "TEMPO OMLAAG");
        case fmt::Cue::LengthenStroke: return i18n::pick("LONGER STROKES", "LANGERE SLAGEN");
        case fmt::Cue::ShortenStroke: return i18n::pick("SHORTER STROKES", "KORTERE SLAGEN");
        case fmt::Cue::PushHarder: return i18n::pick("PUSH HARDER", "HARDER TREKKEN");
        default: return i18n::pick("NO DATA", "GEEN DATA");
    }
}

const char* errText(Err e) {
    switch (e) {
        case Err::Ok: return "";
        case Err::BadName: return i18n::pick("Give it a name", "Geef het een naam");
        case Err::BadLength: return i18n::pick("The length is out of range", "De lengte is buiten bereik");
        case Err::BadPrimary: return i18n::pick("The target range is not valid", "Het doelbereik klopt niet");
        case Err::BadSecondary: return i18n::pick("The second target is not valid", "Het tweede doel klopt niet");
        case Err::NoSteps: return i18n::pick("Add at least one step", "Voeg minstens een stap toe");
        case Err::TooManySteps: return i18n::pick("Too many steps", "Te veel stappen");
        case Err::BadRepeats: return i18n::pick("Repeats must be 1 to 50", "Herhalingen moeten 1 tot 50 zijn");
        case Err::BadRest: return i18n::pick("Recovery is too long", "Herstel is te lang");
        case Err::BadLeadIn: return i18n::pick("Choose 3, 5 or 10 lead-in strokes", "Kies 3, 5 of 10 inleidende slagen");
        case Err::BadGroup: return i18n::pick("The group is not valid", "De groep klopt niet");
        case Err::IgnoredRest: return i18n::pick("A recovery that can never play", "Een herstel dat nooit gespeeld wordt");
        case Err::TooManyEfforts: return i18n::pick("Too many efforts (200 at most)", "Te veel inspanningen (maximaal 200)");
    }
    return "";
}

const char* storeText(store::Result r) {
    switch (r) {
        case store::Result::Ok: return i18n::pick("Saved", "Opgeslagen");
        case store::Result::Invalid: return i18n::pick("Cannot save: not valid", "Opslaan lukt niet: ongeldig");
        case store::Result::Duplicate: return i18n::pick("That name is already used", "Die naam is al in gebruik");
        case store::Result::Full: return i18n::pick("The list is full. Delete one first", "De lijst is vol. Verwijder eerst iets");
        case store::Result::NoCapacity: return i18n::pick("Not enough free memory on the device", "Te weinig geheugen op het apparaat");
        case store::Result::WriteFailed: return i18n::pick("Saving failed. Nothing was changed", "Opslaan mislukt. Er is niets gewijzigd");
        case store::Result::Locked: return i18n::pick("Saved data is from a newer firmware", "Opgeslagen data is van nieuwere firmware");
        default: return i18n::pick("Not found", "Niet gevonden");
    }
}

// Built-in names are data in training_presets.h; the screens show them in the chosen language.
const char* presetExerciseName(int i) {
    switch (i) {
        case 0: return i18n::pick("500 m pace", "500 m tempo");
        case 1: return i18n::pick("20 strokes rate", "20 slagen tempo");
        case 2: return i18n::pick("5 min steady", "5 min rustig");
        case 3: return i18n::pick("20 strokes hard", "20 slagen hard");
        case 4: return i18n::pick("10 strokes easy", "10 slagen rustig");
        default: return "";
    }
}

const char* presetProgramName(int i) {
    switch (i) {
        case 0: return i18n::pick("Mixed example", "Gemengd voorbeeld");
        case 1: return "3 x 500 m";
        case 2: return i18n::pick("4 x 5 min", "4 x 5 min");
        default: return "";
    }
}

Exercise presetExercise(int i) {
    Exercise e = presets::exercise(i);
    setName(e.name, presetExerciseName(i));
    return e;
}

Program presetProgram(int i) {
    Program p = presets::program(i);
    setName(p.name, presetProgramName(i));
    for (int s = 0; s < p.stepCount; s++)
        for (int k = 0; k < presets::EXERCISE_COUNT; k++)
            if (strcmp(p.steps[s].exercise.name, presets::exercise(k).name) == 0) {
                setName(p.steps[s].exercise.name, presetExerciseName(k));
                break;
            }
    return p;
}

Exercise blankExercise() {
    Exercise e;
    setName(e.name, i18n::pick("My exercise", "Mijn oefening"));
    e.type = LengthType::Metres;
    e.length = 500;
    e.primary = {Metric::Split500, 1200, 1250};
    return e;
}

Goal defaultGoal(Metric m) {
    switch (m) {
        case Metric::Split500: return {m, 1200, 1250};
        case Metric::Rate: return {m, 240, 260};
        case Metric::MetresPerStroke: return {m, 90, 110};
        case Metric::HeartRate: return {m, 140, 160};
        default: return Goal{};
    }
}

// ---- drawing primitives ----------------------------------------------------

void text(const char* s, int x, int y, const lgfx::IFont* font, uint16_t color, textdatum_t datum = middle_left) {
    cv.setFont(font);
    cv.setTextSize(1);
    cv.setTextDatum(datum);
    cv.setTextColor(color);
    cv.drawString(s, x, y);
}

// The largest of the bold fonts that fits the width.
const lgfx::IFont* fit(const char* s, int width, const lgfx::IFont* first = F18B) {
    const lgfx::IFont* order[] = {first, F12B, F9};
    for (auto f : order) {
        cv.setFont(f);
        cv.setTextSize(1);
        if (cv.textWidth(s) <= width) return f;
    }
    return F9;
}

void fitText(const char* s, int x, int y, int width, uint16_t color, const lgfx::IFont* first = F18B,
             textdatum_t datum = middle_left) {
    text(s, x, y, fit(s, width, first), color, datum);
}

// Seven-segment digits scaled to fill a box; for the numbers that are read at a glance.
void bigNumber(const char* s, Rect box, uint16_t color) {
    cv.setFont(&fonts::Font7);
    cv.setTextSize(1);
    int tw = cv.textWidth(s), fh = cv.fontHeight();
    float k = 8.0f;
    if (tw > 0) k = fminf(k, box.w / (float)tw);
    k = fminf(k, box.h / (float)fh);
    cv.setTextSize(k);
    cv.setTextDatum(middle_center);
    cv.setTextColor(color);
    cv.drawString(s, box.x + box.w / 2, box.y + box.h / 2);
    cv.setTextSize(1);
}

void drawBtn(Rect r, const char* label, bool lit = false, bool enabled = true, uint16_t fill = 0,
            Act act = Act::None, int i = 0, int j = 0) {
    uint16_t bg = lit ? c.accent : fill ? fill : c.btn;
    int rad = r.h >= 60 ? 16 : 12;
    cv.fillRoundRect(r.x, r.y, r.w, r.h, rad, bg);
    cv.drawRoundRect(r.x, r.y, r.w, r.h, rad, c.dim);
    cv.setTextSize(1);
    const lgfx::IFont* f = fit(label, r.w - 14, r.h < 60 ? F12B : F18B);
    uint16_t color = !enabled ? c.dim : (lit || fill) ? c.bg : c.btnText;
    text(label, r.x + r.w / 2, r.y + r.h / 2, f, color, middle_center);
    if (enabled) {
        press::outline(cv, r.x, r.y, r.w, r.h, rad);
        if (act != Act::None) addHit(r, act, i, j);
    }
}

void iconButton(Rect r, icons::Icon icon, uint16_t fill, Act act, int i = 0, int j = 0) {
    uint16_t bg = fill ? fill : c.btn;
    cv.fillSmoothRoundRect(r.x, r.y, r.w, r.h, 14, bg);
    icons::draw(cv, icon, r.x + r.w / 2, r.y + r.h / 2, 32, fill ? c.bg : c.btnText, bg);
    press::outline(cv, r.x, r.y, r.w, r.h, 14);
    addHit(r, act, i, j);
}

void arrowButton(Rect r, bool up, Act act, int i) {
    cv.fillSmoothRoundRect(r.x, r.y, r.w, r.h, 14, c.btn);
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2, d = up ? -1 : 1;
    cv.fillTriangle(cx, cy + d * 12, cx - 14, cy - d * 10, cx + 14, cy - d * 10, c.btnText);
    press::outline(cv, r.x, r.y, r.w, r.h, 14);
    addHit(r, act, i);
}

void header(const char* title, const char* right = nullptr) {
    cv.fillRect(0, 0, W, HEADER_H, c.bg);
    cv.drawFastHLine(0, HEADER_H - 1, W, c.dim);
    int rightW = 0;
    if (millis() < msgUntil) {
        fitText(msg, W / 2, HEADER_H / 2, W / 2 - 24, c.warn, F12B, middle_center);
    } else if (right && *right) {
        text(right, W - 20, HEADER_H / 2, F12B, c.label, middle_right);
        cv.setFont(F12B);
        rightW = cv.textWidth(right);
    }
    fitText(title, 20, HEADER_H / 2, (millis() < msgUntil ? W / 2 - 40 : W - rightW - 60), c.label, F12B);
}

void body() { cv.fillRect(0, HEADER_H, W, H - HEADER_H, c.bg); }

// A bar of equal tabs under the header. Draws it and starts the scrolling area below it.
void drawTabs(const char* const* names, int count, int active) {
    for (int i = 0; i < count; i++) {
        int x = tabs::tabLeft(i, W, count), x2 = tabs::tabLeft(i + 1, W, count);
        Rect r = {x, HEADER_H, x2 - x, TAB_H};
        bool on = i == active;
        cv.fillRect(r.x, r.y, r.w, r.h, on ? c.accent : c.btn);
        if (i) cv.drawFastVLine(r.x, r.y, r.h, c.dim);
        fitText(names[i], r.x + r.w / 2, r.y + r.h / 2, r.w - 20, on ? c.bg : c.btnText, F18B, middle_center);
        press::outline(cv, r.x, r.y, r.w, r.h, 8);
        addHit(r, Act::Tab, i);
    }
    cv.drawFastHLine(0, HEADER_H + TAB_H - 1, W, c.dim);
    topY = HEADER_H + TAB_H;
}

void scrollbar() {
    int bodyH = H - topY;
    if (contentH <= bodyH) return;
    int bh = std::max(24, bodyH * bodyH / contentH);
    int by = topY + (bodyH - bh) * scroll / (contentH - bodyH);
    cv.fillRect(W - 6, by, 4, bh, c.dim);
}

int maxScroll() { return std::max(0, contentH - (H - topY)); }

// ---- summaries -------------------------------------------------------------

void goalText(char* out, size_t n, const Goal& g) {
    char r[32];
    fmt::rangeText(r, sizeof(r), g.metric, g.lo, g.hi);
    snprintf(out, n, "%s %s", r, fmt::unit(g.metric));
}

// "500 m  2:00-2:05 /500 m | 24-26 spm"
void exerciseText(char* out, size_t n, const Exercise& e) {
    char len[24], p[40], s[40];
    fmt::lengthText(len, sizeof(len), e.type, e.length, strokesWord());
    goalText(p, sizeof(p), e.primary);
    if (e.secondary.metric != Metric::None) {
        goalText(s, sizeof(s), e.secondary);
        snprintf(out, n, "%s  %s | %s", len, p, s);
    } else {
        snprintf(out, n, "%s  %s", len, p);
    }
}

void programSummary(char* out, size_t n, const Program& p) {
    snprintf(out, n, i18n::pick("%d efforts | %d lead-in strokes", "%d inspanningen | %d inleidende slagen"),
             countEfforts(p), (int)p.leadIn);
}

void recoveryText(char* out, size_t n, int seconds) {
    char t[16];
    fmt::restText(t, sizeof(t), seconds);
    snprintf(out, n, i18n::pick("%s recovery", "%s herstel"), t);
}

// ---- menu ------------------------------------------------------------------

// Local time of a saved training ("2026-12-26 12:41"), or a word when the clock was not set.
void whenText(char* out, size_t n, int64_t when) {
    if (when <= 0) {
        snprintf(out, n, "%s", i18n::pick("no date", "geen datum"));
        return;
    }
    time_t t = (time_t)when;
    struct tm l;
    localtime_r(&t, &l);
    strftime(out, n, "%Y-%m-%d %H:%M", &l);
}

enum class RK : uint8_t { Header, Hint, SavedProgram, PresetProgram, SavedExercise, PresetExercise, History };
struct Row {
    RK kind;
    int i;
};
Row rows[48];
int rowCount = 0;

constexpr int ROW_H = 84, HEAD_ROW_H = 44, HINT_ROW_H = 52;

int rowHeight(RK k) { return k == RK::Header ? HEAD_ROW_H : k == RK::Hint ? HINT_ROW_H : ROW_H; }

void buildMenu() {
    rowCount = 0;
    auto add = [](RK k, int i) {
        if (rowCount < 48) rows[rowCount++] = {k, i};
    };
    if (tabs::listsPrograms(menuTab)) {
        add(RK::Header, 0);
        if (!store::programCount()) add(RK::Hint, 0);
        for (int i = 0; i < store::programCount(); i++) add(RK::SavedProgram, i);
        add(RK::Header, 1);
        for (int i = 0; i < presets::PROGRAM_COUNT; i++) add(RK::PresetProgram, i);
    } else if (tabs::listsExercises(menuTab)) {
        add(RK::Header, 2);
        if (!store::libraryCount()) add(RK::Hint, 1);
        for (int i = 0; i < store::libraryCount(); i++) add(RK::SavedExercise, i);
        add(RK::Header, 3);
        for (int i = 0; i < presets::EXERCISE_COUNT; i++) add(RK::PresetExercise, i);
    } else if (tabs::listsHistory(menuTab)) {
        if (!histLoaded) {
            histCount = training_history::list(hist, MAX_HIST);
            histLoaded = true;
        }
        if (!histCount) add(RK::Hint, 2);
        for (int i = 0; i < histCount && rowCount < 48; i++) add(RK::History, i);
    }
}

void drawNewTab() {
    contentH = 0;
    struct Tile {
        const char* title;
        const char* text;
        Act act;
    } tiles[2] = {
        {i18n::pick("NEW PROGRAM", "NIEUW PROGRAMMA"),
         i18n::pick("Chain exercises with repeats, groups and recovery.", "Zet oefeningen achter elkaar met herhalingen, groepen en herstel."),
         Act::NewProgram},
        {i18n::pick("NEW EXERCISE", "NIEUWE OEFENING"),
         i18n::pick("One length with a target range, saved to start on its own or to reuse.", "Een lengte met een doelbereik, om los te starten of opnieuw te gebruiken."),
         Act::NewExercise},
    };
    const int gap = 24, tw = (W - 3 * gap) / 2, ty = topY + gap, th = H - ty - gap;
    for (int k = 0; k < 2; k++) {
        Rect r = {gap + k * (tw + gap), ty, tw, th};
        cv.fillRoundRect(r.x, r.y, r.w, r.h, 20, c.btn);
        cv.drawRoundRect(r.x, r.y, r.w, r.h, 20, c.dim);
        icons::draw(cv, icons::Icon::Plus, r.x + r.w / 2, r.y + th / 2 - 70, 64, c.accent, c.btn);
        fitText(tiles[k].title, r.x + r.w / 2, r.y + th / 2 + 20, r.w - 40, c.fg, F24, middle_center);
        cv.setFont(F12);
        cv.setTextSize(1);
        cv.setTextDatum(middle_center);
        cv.setTextColor(c.label);
        // Two lines at most.
        char line[96];
        strlcpy(line, tiles[k].text, sizeof(line));
        int len = strlen(line), cut = -1;
        if (cv.textWidth(line) > r.w - 48) {
            for (int i = len / 2; i > 0; i--)
                if (line[i] == ' ') {
                    cut = i;
                    break;
                }
        }
        if (cut > 0) {
            line[cut] = 0;
            cv.drawString(line, r.x + r.w / 2, r.y + th / 2 + 72);
            cv.drawString(line + cut + 1, r.x + r.w / 2, r.y + th / 2 + 102);
        } else {
            cv.drawString(line, r.x + r.w / 2, r.y + th / 2 + 72);
        }
        press::outline(cv, r.x, r.y, r.w, r.h, 20);
        addHit(r, tiles[k].act);
    }
}

void drawMenu() {
    buildMenu();
    header(i18n::pick("TRAINING", "TRAINING"));
    body();
    const char* const names[] = {i18n::pick("PROGRAMS", "PROGRAMMA'S"), i18n::pick("EXERCISES", "OEFENINGEN"),
                                 i18n::pick("HISTORY", "GESCHIEDENIS"), i18n::pick("NEW", "NIEUW")};
    drawTabs(names, tabs::MENU_TABS, menuTab);
    if (menuTab == tabs::MenuNew) {
        drawNewTab();
        return;
    }
    contentH = 0;
    for (int k = 0; k < rowCount; k++) contentH += rowHeight(rows[k].kind);
    contentH += 12;
    scroll = std::max(0, std::min(scroll, maxScroll()));
    cv.setClipRect(0, topY, W, H - topY);
    int y = topY - scroll;
    for (int k = 0; k < rowCount; k++) {
        const Row& row = rows[k];
        int h = rowHeight(row.kind);
        if (y + h < topY || y > H) {
            y += h;
            continue;
        }
        char a[64], b[96];
        switch (row.kind) {
            case RK::Header: {
                const char* heads[] = {i18n::pick("MY PROGRAMS", "MIJN PROGRAMMA'S"),
                                       i18n::pick("EXAMPLE PROGRAMS", "VOORBEELDPROGRAMMA'S"),
                                       i18n::pick("MY EXERCISES: TAP ONE TO START IT", "MIJN OEFENINGEN: TIK OM TE STARTEN"),
                                       i18n::pick("EXAMPLES: TAP ONE TO START IT", "VOORBEELDEN: TIK OM TE STARTEN")};
                text(heads[row.i], 24, y + h - 14, F12B, c.accent);
                cv.drawFastHLine(0, y + h - 1, W, c.dim);
                break;
            }
            case RK::Hint:
                text(row.i == 0 ? i18n::pick("No saved programs yet. Build one, or copy an example.", "Nog geen opgeslagen programma's. Maak er een of kopieer een voorbeeld.")
                : row.i == 2 ? i18n::pick("No trainings yet. Each finished training is saved with its recording on the SD card.", "Nog geen trainingen. Elke afgeronde training wordt met de opname op de SD-kaart bewaard.")
                                : i18n::pick("No saved exercises yet. Add one on the NEW tab.", "Nog geen opgeslagen oefeningen. Voeg er een toe op het tabblad NIEUW."),
                     24, y + h / 2, F12, c.label);
                break;
            case RK::History: {
                const training_history::Summary& hs = hist[row.i];
                char when[24], line[120], clock[16];
                whenText(when, sizeof(when), hs.when);
                fmt::clockText(clock, sizeof(clock), hs.seconds);
                snprintf(line, sizeof(line), i18n::pick("%s  |  %.0f m  |  %s  |  %d/%d efforts", "%s  |  %.0f m  |  %s  |  %d/%d inspanningen"),
                         when, hs.workMetres, clock, (int)hs.scored, (int)hs.efforts);
                bool confirm = confirmKind == CONFIRM_HISTORY && confirmIdx == row.i;
                int textW = W - 24 - 74 - 16 - 24 - 220;
                fitText(hs.name[0] ? hs.name : i18n::pick("Training", "Training"), 24, y + 28, textW, c.fg);
                text(line, 24, y + 62, F12, c.label);
                bool done = hs.outcome == Outcome::Completed;
                text(done ? i18n::pick("COMPLETE", "VOLTOOID") : i18n::pick("STOPPED EARLY", "VROEG GESTOPT"),
                     W - 20 - 74 - 16, y + 28, F12B, done ? c.ok : c.warn, middle_right);
                cv.drawFastHLine(0, y + h - 1, W, c.dim);
                addHit({0, y, W - 20 - 74 - 24, h}, Act::OpenHistory, row.i);
                iconButton({W - 20 - 74, y + (h - 64) / 2, 74, 64}, icons::Icon::Trash, confirm ? c.warn : 0, Act::DeleteHistory, row.i);
                if (confirm) text(i18n::pick("Tap again to delete", "Tik nogmaals om te verwijderen"), W - 20 - 74 - 16, y + 62, F12, c.warn, middle_right);
                break;
            }
            default: {
                bool program = row.kind == RK::SavedProgram || row.kind == RK::PresetProgram;
                bool saved = row.kind == RK::SavedProgram || row.kind == RK::SavedExercise;
                Program pp;
                Exercise ee;
                if (row.kind == RK::SavedProgram) pp = *store::programAt(row.i);
                else if (row.kind == RK::PresetProgram) pp = presetProgram(row.i);
                else if (row.kind == RK::SavedExercise) ee = *store::libraryAt(row.i);
                else ee = presetExercise(row.i);
                const char* name = program ? pp.name : ee.name;
                if (program) programSummary(b, sizeof(b), pp);
                else exerciseText(b, sizeof(b), ee);
                int textW = saved ? W - 24 - 2 * 74 - 3 * 16 : W - 24 - 74 - 2 * 16;
                fitText(name, 24, y + 28, textW, c.fg);
                text(b, 24, y + 62, F12, c.label);
                cv.drawFastHLine(0, y + h - 1, W, c.dim);
                Act open = row.kind == RK::SavedProgram ? Act::OpenProgram
                         : row.kind == RK::PresetProgram ? Act::OpenPresetProgram
                         : row.kind == RK::SavedExercise ? Act::OpenExercise : Act::OpenPresetExercise;
                addHit({0, y, textW + 24, h}, open, row.i);
                int by = y + (h - 64) / 2;
                if (saved) {
                    int kind = (int)row.kind;
                    bool confirm = confirmKind == kind && confirmIdx == row.i;
                    Rect del = {W - 20 - 74, by, 74, 64}, edit = {W - 20 - 2 * 74 - 16, by, 74, 64};
                    iconButton(edit, icons::Icon::Pencil, 0, program ? Act::EditProgram : Act::EditExercise, row.i);
                    iconButton(del, icons::Icon::Trash, confirm ? c.warn : 0, program ? Act::DeleteProgram : Act::DeleteExercise, row.i);
                    if (confirm) text(i18n::pick("Tap again to delete", "Tik nogmaals om te verwijderen"), edit.x - 16, y + 62, F12, c.warn, middle_right);
                } else {
                    iconButton({W - 20 - 74, by, 74, 64}, icons::Icon::Copy, 0,
                               program ? Act::CopyPresetProgram : Act::CopyPresetExercise, row.i);
                }
                break;
            }
        }
        y += h;
    }
    cv.clearClipRect();
    scrollbar();
}

// ---- preview ---------------------------------------------------------------

enum class PK : uint8_t { LeadIn, Step, Rest, GroupHead, Finish };
struct PLine {
    PK kind;
    uint8_t indent;
    char a[40];
    char b[80];
};
PLine lines[64];
int lineCount = 0;

void addLine(PK k, int indent, const char* a, const char* b) {
    if (lineCount >= 64) return;
    PLine& l = lines[lineCount++];
    l.kind = k;
    l.indent = (uint8_t)indent;
    strlcpy(l.a, a, sizeof(l.a));
    strlcpy(l.b, b, sizeof(l.b));
}

void buildPreview() {
    lineCount = 0;
    char a[40], b[80], t[24];
    snprintf(a, sizeof(a), i18n::pick("LEAD-IN: %d strokes", "INLEIDING: %d slagen"), (int)work.leadIn);
    addLine(PK::LeadIn, 0, a, i18n::pick("The countdown runs on each catch. Not scored.", "De aftelling loopt per slag. Telt niet mee."));
    int s = 0;
    while (s < work.stepCount) {
        int first, end;
        stepSpan(work, s, first, end);
        int g = work.steps[s].group;
        int indent = 0;
        if (g) {
            const Group& grp = work.groups[g - 1];
            snprintf(a, sizeof(a), i18n::pick("GROUP %d: %d x", "GROEP %d: %d x"), g, (int)grp.repeats);
            b[0] = 0;
            if (grp.repeats > 1 && grp.betweenRepeatsS) {
                fmt::restText(t, sizeof(t), grp.betweenRepeatsS);
                snprintf(b, sizeof(b), i18n::pick("%s between repeats", "%s tussen herhalingen"), t);
            }
            addLine(PK::GroupHead, 0, a, b);
            indent = 1;
        }
        for (int i = first; i < end; i++) {
            const Step& st = work.steps[i];
            if (st.repeats > 1) snprintf(a, sizeof(a), "%d x %s", (int)st.repeats, st.exercise.name);
            else snprintf(a, sizeof(a), "%s", st.exercise.name);
            exerciseText(b, sizeof(b), st.exercise);
            addLine(PK::Step, indent, a, b);
            if (st.repeats > 1 && st.betweenRepeatsS) {
                fmt::restText(t, sizeof(t), st.betweenRepeatsS);
                snprintf(a, sizeof(a), i18n::pick("%s between efforts", "%s tussen inspanningen"), t);
                addLine(PK::Rest, indent, a, "");
            }
            if (i < end - 1 && st.afterS) {
                recoveryText(a, sizeof(a), st.afterS);
                addLine(PK::Rest, indent, a, "");
            }
        }
        int after = g ? work.groups[g - 1].afterS : work.steps[end - 1].afterS;
        if (end < work.stepCount && after) {
            recoveryText(a, sizeof(a), after);
            addLine(PK::Rest, 0, a, "");
        }
        s = end;
    }
    snprintf(a, sizeof(a), i18n::pick("FINISH: %d efforts", "EINDE: %d inspanningen"), countEfforts(work));
    addLine(PK::Finish, 0, a, i18n::pick("The recording stops by itself and shows the results.", "De opname stopt vanzelf en toont de resultaten."));
}

constexpr int PREVIEW_ROW = 52, PREVIEW_FOOT = 96;

void drawPreview() {
    buildPreview();
    char right[48];
    snprintf(right, sizeof(right), i18n::pick("%d efforts", "%d inspanningen"), countEfforts(work));
    header(work.name, right);
    body();
    int listH = H - HEADER_H - PREVIEW_FOOT;
    contentH = lineCount * PREVIEW_ROW + PREVIEW_FOOT + 8;
    scroll = std::max(0, std::min(scroll, maxScroll()));
    cv.setClipRect(0, HEADER_H, W, listH);
    for (int k = 0; k < lineCount; k++) {
        const PLine& l = lines[k];
        int y = HEADER_H + k * PREVIEW_ROW - scroll;
        if (y + PREVIEW_ROW < HEADER_H || y > HEADER_H + listH) continue;
        int x = 24 + l.indent * 36;
        if (l.indent) cv.fillRect(24 + 8, y + 4, 6, PREVIEW_ROW - 8, c.accent);
        switch (l.kind) {
            case PK::Step:
                fitText(l.a, x, y + PREVIEW_ROW / 2, 430 - l.indent * 36, c.fg);
                fitText(l.b, 470, y + PREVIEW_ROW / 2, W - 494, c.label, F12B);
                break;
            case PK::Rest:
                text(l.a, x + 24, y + PREVIEW_ROW / 2, F12, c.label);
                break;
            case PK::GroupHead:
                text(l.a, x, y + PREVIEW_ROW / 2, F12B, c.accent);
                text(l.b, 470, y + PREVIEW_ROW / 2, F12, c.label);
                break;
            default:
                text(l.a, x, y + PREVIEW_ROW / 2, F12B, l.kind == PK::LeadIn ? c.accent : c.ok);
                text(l.b, 470, y + PREVIEW_ROW / 2, F12, c.label);
                break;
        }
    }
    cv.clearClipRect();
    scrollbar();

    int fy = H - PREVIEW_FOOT;
    cv.fillRect(0, fy, W, PREVIEW_FOOT, c.bg);
    cv.drawFastHLine(0, fy, W, c.dim);
    text(i18n::pick("LEAD-IN STROKES", "INLEIDENDE SLAGEN"), 24, fy + PREVIEW_FOOT / 2, F12B, c.label);
    int bx = 330;
    for (uint8_t n : LEAD_IN_CHOICES) {
        drawBtn({bx, fy + 16, 110, 64}, n == 3 ? "3" : n == 5 ? "5" : "10", work.leadIn == n, true, 0, Act::LeadIn, n);
        bx += 126;
    }
    text(i18n::pick("Then tap ARM below. Rowing starts the recording.", "Tik daarna op KLAARZETTEN. Roeien start de opname."), 760, fy + PREVIEW_FOOT / 2, F12, c.label);
}

// ---- program editor --------------------------------------------------------

struct Item {
    bool group;
    int idx;  // step index, or group number
};
Item items[20];
int itemCount = 0;

void buildItems() {
    itemCount = 0;
    for (int i = 0; i < work.stepCount && itemCount < 19; i++) {
        int g = work.steps[i].group;
        if (g && (i == 0 || work.steps[i - 1].group != g)) items[itemCount++] = {true, g};
        items[itemCount++] = {false, i};
    }
}

constexpr int EDIT_ROW = 76;

void stepLine(char* out, size_t n, int i) {
    const Step& st = work.steps[i];
    char e[96], t[24], r[64] = "";
    exerciseText(e, sizeof(e), st.exercise);
    if (st.repeats > 1) {
        fmt::restText(t, sizeof(t), st.betweenRepeatsS);
        snprintf(r, sizeof(r), i18n::pick("  |  %d x, %s between", "  |  %d x, %s tussen"), (int)st.repeats, t);
    }
    snprintf(out, n, "%s%s", e, r);
}

void drawEditProgram() {
    buildItems();
    char right[48];
    snprintf(right, sizeof(right), i18n::pick("%d efforts%s", "%d inspanningen%s"), countEfforts(work), workDirty ? " *" : "");
    char title[48];
    snprintf(title, sizeof(title), "%s", work.name);
    header(title, right);
    addHit({0, 0, 640, HEADER_H}, Act::Rename);
    icons::draw(cv, icons::Icon::Pencil, 600, HEADER_H / 2, 28, c.label, c.bg);
    body();
    contentH = itemCount * EDIT_ROW + 12;
    scroll = std::max(0, std::min(scroll, maxScroll()));
    cv.setClipRect(0, HEADER_H, W, H - HEADER_H);
    if (!itemCount) {
        text(i18n::pick("No steps yet. Tap ADD STEP below.", "Nog geen stappen. Tik op STAP TOEVOEGEN hieronder."), 24, HEADER_H + 60, F18B, c.label);
    }
    char b[160], t[24];
    for (int k = 0; k < itemCount; k++) {
        int y = HEADER_H + k * EDIT_ROW - scroll;
        if (y + EDIT_ROW < HEADER_H || y > H) continue;
        const Item& it = items[k];
        bool selected = it.group ? selGroup == it.idx : selStep == it.idx;
        int g = it.group ? it.idx : work.steps[it.idx].group;
        if (selected) {
            cv.fillRoundRect(8, y + 3, W - 16, EDIT_ROW - 6, 12, c.btn);
            cv.drawRoundRect(8, y + 3, W - 16, EDIT_ROW - 6, 12, c.accent);
        }
        if (g) cv.fillRect(14, y + 6, 8, EDIT_ROW - 12, c.accent);
        int x = g ? 40 : 28;
        int textW = selected && !it.group ? W - x - 5 * 70 - 40 : selected ? W - x - 120 : W - x - 24;
        if (it.group) {
            const Group& grp = work.groups[it.idx - 1];
            char head[48];
            snprintf(head, sizeof(head), i18n::pick("GROUP %d: repeat %d x", "GROEP %d: herhaal %d x"), it.idx, (int)grp.repeats);
            text(head, x, y + EDIT_ROW / 2 - 12, F18B, c.accent);
            b[0] = 0;
            if (grp.repeats > 1) {
                fmt::restText(t, sizeof(t), grp.betweenRepeatsS);
                snprintf(b, sizeof(b), i18n::pick("%s between repeats", "%s tussen herhalingen"), t);
            }
            int last = work.stepCount - 1;
            while (last >= 0 && work.steps[last].group != it.idx) last--;
            if (last < work.stepCount - 1) {
                char r2[40];
                recoveryText(r2, sizeof(r2), grp.afterS);
                size_t len = strlen(b);
                snprintf(b + len, sizeof(b) - len, "%s%s", len ? "  |  " : "", r2);
            }
            text(b, x, y + EDIT_ROW / 2 + 16, F12, c.label);
            addHit({0, y, W, EDIT_ROW}, Act::SelGroup, it.idx);
            if (selected) iconButton({W - 20 - 70, y + 8, 70, EDIT_ROW - 16}, icons::Icon::Pencil, 0, Act::GroupEdit, it.idx);
        } else {
            const Step& st = work.steps[it.idx];
            char head[64];
            snprintf(head, sizeof(head), "%d. %s", it.idx + 1, st.exercise.name);
            fitText(head, x, y + EDIT_ROW / 2 - 12, textW, c.fg);
            stepLine(b, sizeof(b), it.idx);
            cv.setFont(F12);
            fitText(b, x, y + EDIT_ROW / 2 + 17, textW, c.label, F12B);
            bool lastOfGroup = st.group && (it.idx + 1 >= work.stepCount || work.steps[it.idx + 1].group != st.group);
            if (!(it.idx + 1 == work.stepCount) && !lastOfGroup && st.afterS) {
                char r2[40];
                recoveryText(r2, sizeof(r2), st.afterS);
                text(r2, x + textW, y + EDIT_ROW / 2 - 12, F12, c.label, middle_right);
            }
            addHit({0, y, W, EDIT_ROW}, Act::SelStep, it.idx);
            if (selected) {
                int bx = W - 20 - 5 * 70 - 4 * 8, by = y + 10, bh = EDIT_ROW - 20;
                iconButton({bx, by, 70, bh}, icons::Icon::Pencil, 0, Act::StepEdit, it.idx);
                arrowButton({bx + 78, by, 70, bh}, true, Act::StepUp, it.idx);
                arrowButton({bx + 156, by, 70, bh}, false, Act::StepDown, it.idx);
                iconButton({bx + 234, by, 70, bh}, icons::Icon::Copy, 0, Act::StepCopy, it.idx);
                iconButton({bx + 312, by, 70, bh}, icons::Icon::Trash, 0, Act::StepDelete, it.idx);
            }
        }
    }
    cv.clearClipRect();
    scrollbar();
}

// ---- add a step ------------------------------------------------------------

void drawPick() {
    header(i18n::pick("ADD A STEP", "STAP TOEVOEGEN"));
    body();
    int total = 1 + store::libraryCount() + presets::EXERCISE_COUNT;
    contentH = total * ROW_H + 2 * HEAD_ROW_H + 12;
    scroll = std::max(0, std::min(scroll, maxScroll()));
    cv.setClipRect(0, HEADER_H, W, H - HEADER_H);
    int y = HEADER_H - scroll;
    auto row = [&](const char* name, const char* sub, Act act, int idx, bool accent) {
        if (y + ROW_H >= HEADER_H && y <= H) {
            fitText(name, 24, y + 28, W - 60, accent ? c.accent : c.fg);
            text(sub, 24, y + 62, F12, c.label);
            cv.drawFastHLine(0, y + ROW_H - 1, W, c.dim);
            addHit({0, y, W, ROW_H}, act, idx);
        }
        y += ROW_H;
    };
    auto head = [&](const char* name) {
        if (y + HEAD_ROW_H >= HEADER_H && y <= H) {
            text(name, 24, y + HEAD_ROW_H - 14, F12B, c.accent);
            cv.drawFastHLine(0, y + HEAD_ROW_H - 1, W, c.dim);
        }
        y += HEAD_ROW_H;
    };
    row(i18n::pick("NEW CUSTOM EXERCISE", "NIEUWE EIGEN OEFENING"),
        i18n::pick("Name it, then set its length and targets", "Geef een naam, stel lengte en doelen in"), Act::PickNew, 0, true);
    char b[96];
    if (store::libraryCount()) head(i18n::pick("MY EXERCISES", "MIJN OEFENINGEN"));
    for (int i = 0; i < store::libraryCount(); i++) {
        exerciseText(b, sizeof(b), *store::libraryAt(i));
        row(store::libraryAt(i)->name, b, Act::PickLib, i, false);
    }
    head(i18n::pick("EXAMPLES", "VOORBEELDEN"));
    for (int i = 0; i < presets::EXERCISE_COUNT; i++) {
        Exercise e = presetExercise(i);
        exerciseText(b, sizeof(b), e);
        row(e.name, b, Act::PickPreset, i, false);
    }
    cv.clearClipRect();
    scrollbar();
}

// ---- field editors ---------------------------------------------------------

enum Field : uint8_t {
    F_Length, F_PLo, F_PHi, F_SLo, F_SHi,
    F_Repeats, F_Between, F_After, F_GRepeats, F_GBetween, F_GAfter,
};

Exercise* curExercise() { return editLib ? &lib : &work.steps[stepIdx].exercise; }

int goalStep(Metric m, bool coarse) {
    switch (m) {
        case Metric::Split500: return coarse ? 50 : 10;
        case Metric::Rate: return coarse ? 50 : 10;
        case Metric::MetresPerStroke: return coarse ? 10 : 1;
        case Metric::HeartRate: return coarse ? 5 : 1;
        default: return 1;
    }
}

void adjustGoal(Goal& g, bool high, int dir, bool coarse) {
    int step = goalStep(g.metric, coarse);
    int lo = metricMin(g.metric), hi = metricMax(g.metric);
    if (high) {
        g.hi = (int16_t)std::max(lo, std::min(hi, g.hi + dir * step));
        if (g.lo > g.hi) g.lo = g.hi;
    } else {
        g.lo = (int16_t)std::max(lo, std::min(hi, g.lo + dir * step));
        if (g.hi < g.lo) g.hi = g.lo;
    }
}

void markDirty() {
    if (editLib && view == V::EditStep) libDirty = true;
    else workDirty = true;
}

int restStep(bool coarse) { return coarse ? 30 : 5; }

void adjust(int field, int delta) {
    bool coarse = abs(delta) == 2;
    int dir = delta < 0 ? -1 : 1;
    if (view == V::EditGroup) {
        Group& g = work.groups[groupIdx - 1];
        if (field == F_GRepeats) g.repeats = (uint8_t)std::max(1, std::min((int)MAX_REPEATS, g.repeats + dir * (coarse ? 5 : 1)));
        else if (field == F_GBetween) g.betweenRepeatsS = (uint16_t)std::max(0, std::min((int)MAX_REST_S, g.betweenRepeatsS + dir * restStep(coarse)));
        else if (field == F_GAfter) g.afterS = (uint16_t)std::max(0, std::min((int)MAX_REST_S, g.afterS + dir * restStep(coarse)));
        normalizeProgram(work);
        workDirty = true;
        return;
    }
    Exercise& e = *curExercise();
    switch (field) {
        case F_Length: {
            long fine = e.type == LengthType::Metres ? 10 : e.type == LengthType::Strokes ? 1 : 5;
            long big = e.type == LengthType::Metres ? 100 : e.type == LengthType::Strokes ? 10 : 60;
            long maxv = e.type == LengthType::Metres ? MAX_METRES : e.type == LengthType::Strokes ? MAX_STROKES : MAX_SECONDS;
            long v = (long)e.length + dir * (coarse ? big : fine);
            e.length = (uint32_t)std::max(fine, std::min(maxv, v));
            break;
        }
        case F_PLo: adjustGoal(e.primary, false, dir, coarse); break;
        case F_PHi: adjustGoal(e.primary, true, dir, coarse); break;
        case F_SLo: adjustGoal(e.secondary, false, dir, coarse); break;
        case F_SHi: adjustGoal(e.secondary, true, dir, coarse); break;
        default: break;
    }
    if (!editLib) {
        Step& st = work.steps[stepIdx];
        if (field == F_Repeats) st.repeats = (uint8_t)std::max(1, std::min((int)MAX_REPEATS, st.repeats + dir * (coarse ? 5 : 1)));
        else if (field == F_Between) st.betweenRepeatsS = (uint16_t)std::max(0, std::min((int)MAX_REST_S, st.betweenRepeatsS + dir * restStep(coarse)));
        else if (field == F_After) st.afterS = (uint16_t)std::max(0, std::min((int)MAX_REST_S, st.afterS + dir * restStep(coarse)));
        normalizeProgram(work);
    }
    markDirty();
}

void setType(int t) {
    Exercise& e = *curExercise();
    LengthType type = (LengthType)t;
    if (type == e.type) return;
    e.type = type;
    e.length = type == LengthType::Metres ? 500 : type == LengthType::Strokes ? 20 : 300;
    markDirty();
}

void setMetric(bool secondary, int m) {
    Exercise& e = *curExercise();
    Metric metric = (Metric)m;
    if (secondary) {
        if (metric == e.secondary.metric || (metric != Metric::None && metric == e.primary.metric)) return;
        e.secondary = defaultGoal(metric);
    } else {
        if (metric == e.primary.metric || metric == Metric::None) return;
        e.primary = defaultGoal(metric);
        if (e.secondary.metric == e.primary.metric) e.secondary = Goal{};
    }
    normalizeProgram(work);
    markDirty();
}

void stepper(int x, int y, int h, const char* value, int field, bool coarse, int valueW, bool enabled = true,
             int bw = 52) {
    const int gap = 4;
    int cx = x;
    auto b = [&](const char* label, int delta) {
        drawBtn({cx, y, bw, h}, label, false, enabled, 0, Act::Adjust, field, delta);
        cx += bw + gap;
    };
    if (coarse) b("--", -2);
    b("-", -1);
    cv.fillRoundRect(cx, y, valueW, h, 10, c.bg);
    cv.drawRoundRect(cx, y, valueW, h, 10, c.dim);
    fitText(value, cx + valueW / 2, y + h / 2, valueW - 8, enabled ? c.fg : c.dim, F18B, middle_center);
    cx += valueW + gap;
    b("+", 1);
    if (coarse) b("++", 2);
}

// A stepper that spans from x to the right edge: four buttons of bw and the value in the rest.
void wideStepper(int x, int y, int h, const char* value, int field, bool enabled = true) {
    const int bw = 112;
    stepper(x, y, h, value, field, true, W - 24 - x - 4 * bw - 4 * 4, enabled, bw);
}

// One choice of a row of choices that share the width from x to the right edge.
void choice(int x, int y, int h, int index, int count, const char* label, bool lit, bool enabled, Act act, int arg) {
    const int gap = 10;
    int span = W - 24 - x;
    int w = (span - (count - 1) * gap) / count;
    drawBtn({x + index * (w + gap), y, w, h}, label, lit, enabled, 0, act, arg);
}

void goalValue(char* out, size_t n, const Goal& g, bool high) {
    char value[24];
    fmt::valueText(value, sizeof(value), g.metric, high ? g.hi : g.lo, false);
    snprintf(out, n, "%s %s", value, fmt::unit(g.metric));
}

const char* const NO = "";

void drawEditStep() {
    Exercise& e = *curExercise();
    char title[64];
    if (editLib) snprintf(title, sizeof(title), "%s: %s", i18n::pick("EXERCISE", "OEFENING"), e.name);
    else snprintf(title, sizeof(title), i18n::pick("STEP %d: %s", "STAP %d: %s"), stepIdx + 1, e.name);
    header(title, libDirty || workDirty ? "*" : NO);
    body();
    int count = tabs::editorTabs(!editLib);
    editTab = tabs::clampTab(editTab, count);
    const char* const names[] = {i18n::pick("LENGTH", "LENGTE"), i18n::pick("GOAL", "DOEL"),
                                 i18n::pick("SECONDARY GOAL", "TWEEDE DOEL"), i18n::pick("REPEATS", "HERHALING")};
    drawTabs(names, count, editTab);

    const int labelX = 24, fx = 270, rowH = 104, bh = 84;
    int y = topY + 16;
    auto label = [&](const char* t, int yy) { fitText(t, labelX, yy + bh / 2, fx - labelX - 12, c.label, F12B); };
    char v[32];

    if (editTab == tabs::EditLength) {
        label(i18n::pick("NAME", "NAAM"), y);
        Rect nameBox = {fx, y, W - 24 - fx, bh};
        drawBtn(nameBox, e.name, false, true, 0, Act::Rename, 1);
        icons::draw(cv, icons::Icon::Pencil, nameBox.x + nameBox.w - 40, nameBox.y + bh / 2, 32, c.label, c.btn);
        y += rowH;

        label(i18n::pick("LENGTH IN", "LENGTE IN"), y);
        for (int i = 0; i < 3; i++) {
            LengthType t = (LengthType)(i + 1);
            choice(fx, y, bh, i, 3, typeName(t), e.type == t, true, Act::SetType, i + 1);
        }
        y += rowH;

        label(i18n::pick("LENGTH", "LENGTE"), y);
        fmt::lengthText(v, sizeof(v), e.type, e.length, strokesWord());
        wideStepper(fx, y, bh, v, F_Length);
        y += rowH;

        if (!editLib)
            drawBtn({fx, y + 4, W - 24 - fx, 64}, i18n::pick("SAVE TO MY EXERCISES", "BEWAAR IN MIJN OEFENINGEN"), false, true, 0,
                    Act::SaveToLibrary);
    } else if (editTab == tabs::EditGoal) {
        label(i18n::pick("TARGET", "DOEL"), y);
        for (int m = 1; m <= 4; m++) choice(fx, y, bh, m - 1, 4, metricName((Metric)m), e.primary.metric == (Metric)m, true, Act::SetPMetric, m);
        y += rowH;
        label(i18n::pick("FROM", "VAN"), y);
        goalValue(v, sizeof(v), e.primary, false);
        wideStepper(fx, y, bh, v, F_PLo);
        y += rowH;
        label(i18n::pick("TO", "TOT"), y);
        goalValue(v, sizeof(v), e.primary, true);
        wideStepper(fx, y, bh, v, F_PHi);
    } else if (editTab == tabs::EditSecondary) {
        label(i18n::pick("SECOND TARGET", "TWEEDE DOEL"), y);
        choice(fx, y, bh, 0, 5, i18n::pick("OFF", "UIT"), e.secondary.metric == Metric::None, true, Act::SetSMetric, 0);
        for (int m = 1; m <= 4; m++)
            choice(fx, y, bh, m, 5, metricName((Metric)m), e.secondary.metric == (Metric)m, e.primary.metric != (Metric)m,
                   Act::SetSMetric, m);
        y += rowH;
        if (e.secondary.metric == Metric::None) {
            text(i18n::pick("Optional. The work screen shows it next to the main target.", "Optioneel. Het werkscherm toont het naast het hoofddoel."),
                 labelX, y + 20, F12, c.label);
        } else {
            label(i18n::pick("FROM", "VAN"), y);
            goalValue(v, sizeof(v), e.secondary, false);
            wideStepper(fx, y, bh, v, F_SLo);
            y += rowH;
            label(i18n::pick("TO", "TOT"), y);
            goalValue(v, sizeof(v), e.secondary, true);
            wideStepper(fx, y, bh, v, F_SHi);
        }
    } else {
        Step& st = work.steps[stepIdx];
        bool lastOfGroup = st.group && (stepIdx + 1 >= work.stepCount || work.steps[stepIdx + 1].group != st.group);
        bool lastStep = stepIdx + 1 == work.stepCount;
        const int blockH = 128;
        y = topY + 12;
        text(i18n::pick("REPEATS", "HERHALINGEN"), 24, y + 12, F12B, c.label);
        snprintf(v, sizeof(v), "%d x", (int)st.repeats);
        wideStepper(24, y + 30, bh, v, F_Repeats);
        y += blockH;
        text(i18n::pick("RECOVERY BETWEEN REPEATS", "HERSTEL TUSSEN HERHALINGEN"), 24, y + 12, F12B, c.label);
        fmt::restText(v, sizeof(v), st.betweenRepeatsS);
        wideStepper(24, y + 30, bh, v, F_Between, st.repeats > 1);
        y += blockH;
        text(i18n::pick("RECOVERY BEFORE NEXT STEP", "HERSTEL VOOR VOLGENDE STAP"), 24, y + 12, F12B, c.label);
        bool afterUsed = !lastStep && !lastOfGroup;
        if (afterUsed) fmt::restText(v, sizeof(v), st.afterS);
        else snprintf(v, sizeof(v), "-");
        wideStepper(24, y + 30, bh, v, F_After, afterUsed);
    }

    Err problem = validateExercise(e);
    if (problem != Err::Ok) text(errText(problem), 24, H - 22, F12B, c.warn);
}

void drawEditGroup() {
    const Group& g = work.groups[groupIdx - 1];
    char title[48];
    snprintf(title, sizeof(title), i18n::pick("GROUP %d", "GROEP %d"), groupIdx);
    header(title, workDirty ? "*" : NO);
    body();
    const int bh = 56, cx = 400, rowH = 84;
    int y = HEADER_H + 40;
    char v[32];
    text(i18n::pick("REPEAT THE GROUP", "HERHAAL DE GROEP"), 24, y + bh / 2, F18B, c.fg);
    snprintf(v, sizeof(v), "%d x", (int)g.repeats);
    stepper(cx, y, bh, v, F_GRepeats, false, 200);
    y += rowH;
    text(i18n::pick("RECOVERY BETWEEN REPEATS", "HERSTEL TUSSEN HERHALINGEN"), 24, y + bh / 2, F18B, c.fg);
    fmt::restText(v, sizeof(v), g.betweenRepeatsS);
    stepper(cx + 100, y, bh, v, F_GBetween, false, 200, g.repeats > 1);
    y += rowH;
    int last = work.stepCount - 1;
    while (last >= 0 && work.steps[last].group != groupIdx) last--;
    bool afterUsed = last < work.stepCount - 1;
    text(i18n::pick("RECOVERY BEFORE NEXT STEP", "HERSTEL VOOR VOLGENDE STAP"), 24, y + bh / 2, F18B, c.fg);
    if (afterUsed) fmt::restText(v, sizeof(v), g.afterS);
    else snprintf(v, sizeof(v), "-");
    stepper(cx + 100, y, bh, v, F_GAfter, false, 200, afterUsed);
    y += rowH;
    text(i18n::pick("The steps of the group repeat together, in order.", "De stappen van de groep herhalen samen, op volgorde."), 24, y + 20, F12, c.label);
}

// ---- results ---------------------------------------------------------------

const fmt::Words& words() {
    static fmt::Words w;
    w = {i18n::pick("avg", "gem."), i18n::pick("in range", "in bereik"), i18n::pick("no data", "geen data")};
    return w;
}

void repTag(char* out, size_t n, const PlannedEffort* pe) {
    out[0] = 0;
    if (!pe) return;
    size_t len = 0;
    if (pe->groupRepeats > 1) len += snprintf(out + len, n - len, i18n::pick("round %d/%d", "ronde %d/%d"), (int)pe->groupRepeat, (int)pe->groupRepeats);
    if (pe->repeats > 1) snprintf(out + len, n - len, "%s%s %d/%d", len ? ", " : "", i18n::pick("rep", "herh."), (int)pe->repeat, (int)pe->repeats);
}

// Where a results screen gets its efforts: the training that just finished, or a saved one.
struct ResultsSrc {
    int total;
    int scored;
    Outcome outcome;
    const Totals* totals;
    const EffortResult* (*result)(int);
    const PlannedEffort* (*plan)(int);
    const char* (*name)(int);
};

const ResultsSrc& liveSrc() {
    static const ResultsSrc src = {
        0, 0, Outcome::None, nullptr,
        [](int i) { return session::controller().result(i); },
        [](int i) { return session::controller().planned(i); },
        [](int i) -> const char* {
            const Exercise* e = session::controller().exercise(i);
            return e ? e->name : "";
        }};
    return src;
}

const ResultsSrc& savedSrc() {
    static const ResultsSrc src = {
        0, 0, Outcome::None, nullptr,
        [](int i) -> const EffortResult* { return saved && i >= 0 && i < saved->count ? &saved->efforts[i].result : nullptr; },
        [](int i) -> const PlannedEffort* { return saved && i >= 0 && i < saved->count ? &saved->efforts[i].result.plan : nullptr; },
        [](int i) -> const char* { return saved && i >= 0 && i < saved->count ? saved->efforts[i].name : ""; }};
    return src;
}

void effortTitle(const ResultsSrc& src, char* out, size_t n, int i) {
    const char* name = src.name(i);
    char tag[40];
    repTag(tag, sizeof(tag), src.plan(i));
    if (!name || !name[0]) out[0] = 0;
    else if (tag[0]) snprintf(out, n, "%s (%s)", name, tag);
    else snprintf(out, n, "%s", name);
}

void goalLine(char* out, size_t n, const GoalResult& g) {
    char r[96];
    fmt::resultLine(r, sizeof(r), g, words());
    snprintf(out, n, "%s  %s", metricName(g.metric), r);
}

int resultRowHeight(const EffortResult* r) {
    if (!r || r->status == Status::NotRun) return 52;
    int h = 56;
    if (r->primary.metric != Metric::None) h += 32;
    if (r->secondary.metric != Metric::None) h += 32;
    if (r->gpsGapS > 0.5 || r->hrGapS > 0.5) h += 28;
    return h + 12;
}

constexpr int RESULT_HEAD = 108;

void drawResults(const ResultsSrc& src, const char* title, const char* right) {
    header(title, right);
    body();
    int total = src.total;
    const Totals& t = *src.totals;
    contentH = RESULT_HEAD;
    for (int i = 0; i < total; i++) contentH += resultRowHeight(src.result(i));
    contentH += 12;
    scroll = std::max(0, std::min(scroll, maxScroll()));
    cv.setClipRect(0, HEADER_H, W, H - HEADER_H);
    int y = HEADER_H - scroll;

    char a[64], b[64], d[64];
    fmt::clockText(a, sizeof(a), t.seconds);
    snprintf(b, sizeof(b), "%.0f m", t.workMetres);
    snprintf(d, sizeof(d), "%u", (unsigned)t.workStrokes);
    struct Cell {
        const char* label;
        char* value;
    } cells[] = {{i18n::pick("TOTAL TIME", "TOTALE TIJD"), a},
                 {i18n::pick("WORK DISTANCE", "AFSTAND WERK"), b},
                 {i18n::pick("WORK STROKES", "SLAGEN WERK"), d}};
    char efforts[32];
    snprintf(efforts, sizeof(efforts), "%d / %d", src.scored, total);
    int cw = (W - 48) / 4;
    for (int k = 0; k < 3; k++) {
        text(cells[k].label, 24 + k * cw, y + 20, F9, c.label);
        text(cells[k].value, 24 + k * cw, y + 58, F24, c.fg);
    }
    text(i18n::pick("EFFORTS COMPLETE", "INSPANNINGEN KLAAR"), 24 + 3 * cw, y + 20, F9, c.label);
    text(efforts, 24 + 3 * cw, y + 58, F24, src.scored == total ? c.ok : c.warn);
    cv.drawFastHLine(0, y + RESULT_HEAD - 8, W, c.dim);
    y += RESULT_HEAD;

    for (int i = 0; i < total; i++) {
        const EffortResult* r = src.result(i);
        int h = resultRowHeight(r);
        if (y + h >= HEADER_H && y <= H) {
            char title[80], line[120];
            snprintf(title, sizeof(title), "%d. ", i + 1);
            effortTitle(src, title + strlen(title), sizeof(title) - strlen(title), i);
            const char* status = !r || r->status == Status::NotRun ? i18n::pick("NOT RUN", "NIET GEDAAN")
                               : r->status == Status::Incomplete ? i18n::pick("INCOMPLETE", "ONVOLTOOID") : i18n::pick("COMPLETE", "VOLTOOID");
            uint16_t sc = !r || r->status == Status::NotRun ? c.dim : r->status == Status::Incomplete ? c.warn : c.ok;
            fitText(title, 24, y + 24, 640, r && r->status != Status::NotRun ? c.fg : c.label);
            text(status, W - 24, y + 24, F12B, sc, middle_right);
            if (r && r->status != Status::NotRun) {
                char tm[16], sum[64];
                fmt::clockText(tm, sizeof(tm), r->seconds);
                snprintf(sum, sizeof(sum), "%s  |  %.0f m  |  %u %s", tm, r->metres, (unsigned)r->strokes, strokesWord());
                text(sum, 680, y + 24, F12, c.label);
                int ly = y + 56;
                if (r->primary.metric != Metric::None) {
                    goalLine(line, sizeof(line), r->primary);
                    fitText(line, 48, ly, W - 72, r->primary.available ? c.fg : c.label, F12B);
                    ly += 32;
                }
                if (r->secondary.metric != Metric::None) {
                    goalLine(line, sizeof(line), r->secondary);
                    fitText(line, 48, ly, W - 72, r->secondary.available ? c.fg : c.label, F12B);
                    ly += 32;
                }
                if (r->gpsGapS > 0.5 || r->hrGapS > 0.5) {
                    char gap[96] = "";
                    size_t len = 0;
                    if (r->gpsGapS > 0.5) len += snprintf(gap, sizeof(gap), i18n::pick("GPS lost for %.0f s", "GPS kwijt voor %.0f s"), r->gpsGapS);
                    if (r->hrGapS > 0.5) snprintf(gap + len, sizeof(gap) - len, i18n::pick("%sno heart rate for %.0f s", "%sgeen hartslag voor %.0f s"), len ? ", " : "", r->hrGapS);
                    text(gap, 48, ly, F9, c.warn);
                }
            }
            cv.drawFastHLine(0, y + h - 1, W, c.dim);
        }
        y += h;
    }
    cv.clearClipRect();
    scrollbar();
}

void drawResultsLive() {
    const Controller& ctl = session::controller();
    ResultsSrc src = liveSrc();
    src.total = ctl.effortCount();
    src.scored = ctl.scoredEfforts();
    src.outcome = ctl.outcome();
    src.totals = &ctl.totals();
    drawResults(src, src.outcome == Outcome::Cancelled ? i18n::pick("TRAINING STOPPED EARLY", "TRAINING VROEG GESTOPT")
                                                       : i18n::pick("TRAINING COMPLETE", "TRAINING KLAAR"), nullptr);
}

void drawSaved() {
    if (!saved) return;
    ResultsSrc src = savedSrc();
    src.total = saved->count;
    src.scored = saved->head.scored;
    src.outcome = saved->head.outcome;
    src.totals = &saved->totals;
    char title[64], when[24];
    whenText(when, sizeof(when), saved->head.when);
    snprintf(title, sizeof(title), "%s  %s", saved->head.name[0] ? saved->head.name : i18n::pick("Training", "Training"), when);
    drawResults(src, title, saved->head.outcome == Outcome::Cancelled ? i18n::pick("STOPPED EARLY", "VROEG GESTOPT") : i18n::pick("COMPLETE", "VOLTOOID"));
}

// ---- live ------------------------------------------------------------------

void nextText(char* out, size_t n, int effort) {
    const Controller& ctl = session::controller();
    const PlannedEffort* pe = ctl.planned(effort);
    char tgt[120], rec[48];
    if (!pe || effort + 1 >= ctl.effortCount()) {
        snprintf(out, n, "%s", i18n::pick("This is the last effort. The recording stops by itself.", "Dit is de laatste inspanning. De opname stopt vanzelf."));
        return;
    }
    exerciseText(tgt, sizeof(tgt), *ctl.exercise(effort + 1));
    if (pe->recoveryS > 0) {
        recoveryText(rec, sizeof(rec), pe->recoveryS);
        snprintf(out, n, i18n::pick("NEXT: %s, then %s: %s", "DAARNA: %s, dan %s: %s"), rec, ctl.exercise(effort + 1)->name, tgt);
    } else {
        snprintf(out, n, i18n::pick("NEXT: %s: %s", "DAARNA: %s: %s"), ctl.exercise(effort + 1)->name, tgt);
    }
}

void drawGuide(Rect box, const Goal& g, bool primary, const metrics::View& mv) {
    if (g.metric == Metric::None) return;
    int live = fmt::liveValue(g.metric, mv.split, mv.rate, mv.dps, mv.hr);
    fmt::Judge j = fmt::judge(g, live);
    fmt::Cue cue = fmt::cue(g.metric, j);
    uint16_t col = j == fmt::Judge::InRange ? c.ok : j == fmt::Judge::NoData ? c.label : c.warn;
    char v[24] = "--", t[48], head[40];
    if (live > 0) {
        // Whole seconds and whole strokes per minute read at a glance; strokes keep their decimal.
        int shown = (g.metric == Metric::Split500 || g.metric == Metric::Rate) ? (live + 5) / 10 * 10 : live;
        fmt::valueText(v, sizeof(v), g.metric, shown, g.metric == Metric::MetresPerStroke);
    }
    snprintf(head, sizeof(head), "%s %s", metricName(g.metric), fmt::unit(g.metric));
    text(head, box.x, box.y + 14, F12B, c.label);
    goalText(t, sizeof(t), g);
    if (primary) {
        bigNumber(v, {box.x, box.y + 30, box.w, 150}, col);
        char tg[64];
        snprintf(tg, sizeof(tg), "%s %s", i18n::pick("TARGET", "DOEL"), t);
        text(tg, box.x + box.w / 2, box.y + 196, F18B, c.fg, middle_center);
        fitText(cueText(cue), box.x + box.w / 2, box.y + 246, box.w, col, F24, middle_center);
    } else {
        text(v, box.x, box.y + 58, F24, col);
        char tg[64];
        snprintf(tg, sizeof(tg), "%s %s", i18n::pick("TARGET", "DOEL"), t);
        text(tg, box.x + 170, box.y + 40, F12B, c.fg);
        text(cueText(cue), box.x + 170, box.y + 76, F18B, col);
    }
}

void drawLeadIn(const training::View& v) {
    const Controller& ctl = session::controller();
    char right[32];
    snprintf(right, sizeof(right), i18n::pick("%d efforts", "%d inspanningen"), v.efforts);
    header(i18n::pick("LEAD-IN: GET READY", "INLEIDING: MAAK JE KLAAR"), right);
    body();
    Rect left = {24, HEADER_H + 20, 560, 380};
    cv.drawRoundRect(left.x, left.y, left.w, left.h, 20, c.dim);
    if (fmt::goNext(v.countdown)) {
        cv.setFont(F24);
        cv.setTextSize(2.2f);
        cv.setTextDatum(middle_center);
        cv.setTextColor(c.ok);
        cv.drawString(i18n::pick("GO NEXT", "NU!"), left.x + left.w / 2, left.y + 170);
        cv.setTextSize(1);
        text(i18n::pick("the next catch starts the work", "de volgende slag start het werk"), left.x + left.w / 2, left.y + 320, F12B, c.label, middle_center);
    } else {
        char n[8];
        snprintf(n, sizeof(n), "%d", v.countdown);
        bigNumber(n, {left.x + 20, left.y + 20, left.w - 40, 270}, c.accent);
        text(i18n::pick("catches to go", "slagen te gaan"), left.x + left.w / 2, left.y + 330, F18B, c.label, middle_center);
    }
    // First target.
    const Exercise* e = ctl.exercise(0);
    int x = 620;
    text(i18n::pick("FIRST TARGET", "EERSTE DOEL"), x, HEADER_H + 36, F12B, c.label);
    if (e) {
        char len[32], t[64];
        fitText(e->name, x, HEADER_H + 92, W - x - 24, c.fg, F24);
        fmt::lengthText(len, sizeof(len), e->type, e->length, strokesWord());
        text(len, x, HEADER_H + 160, F24, c.accent);
        goalText(t, sizeof(t), e->primary);
        text(metricName(e->primary.metric), x, HEADER_H + 230, F12B, c.label);
        fitText(t, x, HEADER_H + 272, W - x - 24, c.fg, F24);
        if (e->secondary.metric != Metric::None) {
            goalText(t, sizeof(t), e->secondary);
            text(metricName(e->secondary.metric), x, HEADER_H + 330, F12B, c.label);
            fitText(t, x, HEADER_H + 368, W - x - 24, c.fg, F18B);
        }
    }
    text(i18n::pick("Row on. The countdown follows your catches. No tap needed.", "Roei maar door. De aftelling volgt je slagen. Tikken hoeft niet."), 24, H - 52, F12, c.label);
}

void drawResultStrip(Rect r, int index, bool recovery) {
    const Controller& ctl = session::controller();
    const EffortResult* res = ctl.result(index);
    if (!res) return;
    cv.fillRoundRect(r.x, r.y, r.w, r.h, 14, c.btn);
    char title[80], line[120];
    effortTitle(liveSrc(), title, sizeof(title), index);
    char head[96];
    snprintf(head, sizeof(head), "%s  %s", i18n::pick("PREVIOUS", "VORIGE"), title);
    fitText(head, r.x + 16, r.y + 22, r.w - 32, c.label, F12B);
    int ly = r.y + 54;
    const GoalResult* goals[2] = {&res->primary, &res->secondary};
    for (auto g : goals) {
        if (g->metric == Metric::None) continue;
        goalLine(line, sizeof(line), *g);
        fitText(line, r.x + 16, ly, r.w - 32, g->available ? c.fg : c.label, F12B);
        ly += recovery ? 34 : 30;
    }
}

void drawWork(const training::View& v, const metrics::View& mv) {
    const Controller& ctl = session::controller();
    const Exercise* e = ctl.exercise(v.effort);
    const PlannedEffort* pe = ctl.planned(v.effort);
    if (!e) return;
    char title[96], tag[40], right[32];
    repTag(tag, sizeof(tag), pe);
    snprintf(title, sizeof(title), "%s%s%s", e->name, tag[0] ? "  |  " : "", tag);
    snprintf(right, sizeof(right), i18n::pick("EFFORT %d / %d", "INSPANNING %d / %d"), v.effort + 1, v.efforts);
    header(title, right);
    body();

    // Remaining: the largest number on the screen.
    char big[24], unit[24];
    if (e->type == LengthType::Metres) {
        snprintf(big, sizeof(big), "%d", fmt::remainingWhole(e->type, v.remaining));
        snprintf(unit, sizeof(unit), "%s", i18n::pick("metres to go", "meter te gaan"));
    } else if (e->type == LengthType::Strokes) {
        snprintf(big, sizeof(big), "%d", fmt::remainingWhole(e->type, v.remaining));
        snprintf(unit, sizeof(unit), "%s", i18n::pick("strokes to go", "slagen te gaan"));
    } else {
        fmt::clockText(big, sizeof(big), fmt::remainingWhole(e->type, v.remaining));
        snprintf(unit, sizeof(unit), "%s", i18n::pick("time to go", "tijd te gaan"));
    }
    bool recent = v.lastResult >= 0 && millis() - resultSeenAt < RECENT_RESULT_MS;
    int stripH = recent ? 124 : 0;
    int mainH = H - HEADER_H - 84 - stripH;
    Rect left = {16, HEADER_H + 8, 600, mainH - 16};
    cv.drawRoundRect(left.x, left.y, left.w, left.h, 20, c.dim);
    bigNumber(big, {left.x + 16, left.y + 12, left.w - 32, left.h - 80}, c.fg);
    text(unit, left.x + left.w / 2, left.y + left.h - 34, F18B, c.label, middle_center);

    Rect right1 = {656, HEADER_H + 8, 608, 280};
    drawGuide(right1, e->primary, true, mv);
    if (e->secondary.metric != Metric::None) {
        cv.drawFastHLine(656, HEADER_H + mainH - 108, 608, c.dim);
        drawGuide({656, HEADER_H + mainH - 100, 608, 90}, e->secondary, false, mv);
    }

    int y = HEADER_H + mainH;
    bool gpsGoal = e->type == LengthType::Metres || e->primary.metric == Metric::Split500 || e->secondary.metric == Metric::Split500;
    if (v.gpsLost && gpsGoal) {
        cv.fillRoundRect(left.x + 20, left.y + 12, left.w - 40, 44, 10, c.warn);
        text(i18n::pick("NO GPS: DISTANCE PAUSED", "GEEN GPS: AFSTAND STAAT STIL"), left.x + left.w / 2, left.y + 34, F12B, c.bg, middle_center);
    } else if (v.hrLost && (e->primary.metric == Metric::HeartRate || e->secondary.metric == Metric::HeartRate)) {
        cv.fillRoundRect(left.x + 20, left.y + 12, left.w - 40, 44, 10, c.warn);
        text(i18n::pick("NO HEART RATE SIGNAL", "GEEN HARTSLAGSIGNAAL"), left.x + left.w / 2, left.y + 34, F12B, c.bg, middle_center);
    }
    if (recent) drawResultStrip({16, y + 4, W - 32, stripH - 8}, v.lastResult, false);
    char nx[200];
    nextText(nx, sizeof(nx), v.effort);
    cv.drawFastHLine(0, H - 84, W, c.dim);
    fitText(nx, 24, H - 42, W - 48, c.accent, F18B);
}

void drawRecovery(const training::View& v) {
    const Controller& ctl = session::controller();
    char right[32];
    snprintf(right, sizeof(right), i18n::pick("NEXT: EFFORT %d / %d", "VOLGENDE: INSPANNING %d / %d"), v.effort + 1, v.efforts);
    header(i18n::pick("RECOVERY", "HERSTEL"), right);
    body();
    char t[16];
    fmt::clockText(t, sizeof(t), ceil(v.recoveryLeftS));
    bigNumber(t, {W / 2 - 300, HEADER_H + 10, 600, 190}, c.accent);
    text(i18n::pick("until the next effort starts by itself", "tot de volgende inspanning vanzelf start"), W / 2, HEADER_H + 220, F18B, c.label, middle_center);
    int y = HEADER_H + 252, h = H - y - 12;
    if (v.lastResult >= 0) drawResultStrip({16, y, 620, h}, v.lastResult, true);
    const Exercise* e = ctl.exercise(v.effort);
    if (e) {
        Rect r = {656, y, 608, h};
        cv.fillRoundRect(r.x, r.y, r.w, r.h, 14, c.btn);
        char len[32], tgt[64];
        text(i18n::pick("NEXT TARGET", "VOLGEND DOEL"), r.x + 16, r.y + 22, F12B, c.label);
        fitText(e->name, r.x + 16, r.y + 56, r.w - 32, c.fg);
        fmt::lengthText(len, sizeof(len), e->type, e->length, strokesWord());
        text(len, r.x + 16, r.y + 92, F18B, c.accent);
        goalText(tgt, sizeof(tgt), e->primary);
        fitText(tgt, r.x + 16, r.y + 128, r.w - 32, c.fg, F18B);
        if (e->secondary.metric != Metric::None) {
            goalText(tgt, sizeof(tgt), e->secondary);
            fitText(tgt, r.x + 16, r.y + 160, r.w - 32, c.label, F12B);
        }
    }
}

void drawLive() {
    training::View v = session::view();
    metrics::View mv = metrics::view();
    if (v.lastResult != seenResult) {
        seenResult = v.lastResult;
        resultSeenAt = millis();
    }
    switch (v.phase) {
        case Phase::LeadIn: drawLeadIn(v); break;
        case Phase::Recovery: drawRecovery(v); break;
        default: drawWork(v, mv); break;
    }
}

// ---- actions ---------------------------------------------------------------

void openPreview(const Program& p, int slot, V from) {
    work = p;
    workSlot = slot;
    workDirty = false;
    previewFrom = from;
    view = V::Preview;
    scroll = 0;
    msg[0] = 0;
}

void openEditor(const Program& p, int slot) {
    work = p;
    workSlot = slot;
    workDirty = false;
    selStep = work.stepCount ? 0 : -1;
    selGroup = 0;
    view = V::EditProgram;
    scroll = 0;
}

void selectStep(int i) {
    selStep = i;
    selGroup = 0;
}

void startName(NameFor target) {
    nameFor = target;
    const char* cur = target == NameFor::Program ? work.name : curExercise()->name;
    osk::start(cur, NAME_LEN - 1, osk::Kind::Name);
    naming = true;
}

void finishName() {
    char name[NAME_LEN];
    setName(name, osk::text());
    if (!validName(name)) {
        message(errText(Err::BadName));
        return;
    }
    if (nameFor == NameFor::Program) setName(work.name, name);
    else setName(curExercise()->name, name);
    markDirty();
    if (nameFor == NameFor::Program) workDirty = true;
    naming = false;
}

bool addStep(const Exercise& e) {
    int at = work.stepCount, into = 0;
    if (selGroup) {
        int last = work.stepCount - 1;
        while (last >= 0 && work.steps[last].group != selGroup) last--;
        at = last + 1;
    } else if (selStep >= 0) {
        at = selStep + 1;
        into = work.steps[selStep].group;
    }
    if (!insertStep(work, at, e, into)) {
        message(errText(Err::TooManySteps));
        return false;
    }
    selectStep(at);
    workDirty = true;
    return true;
}

void saveProgramNow() {
    normalizeProgram(work);
    Err why = Err::Ok;
    store::Result r = store::saveProgram(work, workSlot, &why);
    if (r == store::Result::Invalid) {
        message(errText(why));
    } else {
        message(storeText(r));
        if (r == store::Result::Ok) {
            workDirty = false;
            workSlot = store::findProgram(work.name);
        }
    }
}

void saveExerciseNow(const Exercise& e, int slot, bool leave) {
    Err why = Err::Ok;
    store::Result r = store::saveExercise(e, slot, &why);
    if (r == store::Result::Invalid) {
        message(errText(why));
        return;
    }
    message(storeText(r));
    if (r == store::Result::Ok && leave) {
        libDirty = false;
        menuTab = tabs::MenuExercises;
        view = V::Menu;
        scroll = 0;
    }
}

void newProgram() {
    Program p;
    setName(p.name, i18n::pick("My program", "Mijn programma"));
    int n = 2;
    char base[NAME_LEN];
    strlcpy(base, p.name, sizeof(base));
    while (store::findProgram(p.name) >= 0 && n < 99) snprintf(p.name, sizeof(p.name), "%.18s %d", base, n++);
    menuTab = tabs::MenuPrograms;
    openEditor(p, -1);
}

void newExercise() {
    lib = blankExercise();
    libSlot = -1;
    editLib = true;
    libDirty = true;
    editTab = tabs::EditLength;
    menuTab = tabs::MenuExercises;
    view = V::EditStep;
    scroll = 0;
}

void arm() {
    normalizeProgram(work);
    ArmResult r = session::arm(work);
    if (r.ok()) {
        seenResult = -1;
        scroll = 0;
        msg[0] = 0;
        dirty = true;
        return;
    }
    switch (r.refusal) {
        case Refusal::Invalid: message(errText(r.err)); break;
        case Refusal::Busy: message(i18n::pick("A recording is already running", "Er loopt al een opname")); break;
        default: message(i18n::pick("The recording could not start", "De opname kon niet starten")); break;
    }
}

void perform(const Hit& h) {
    Program tmp;
    switch (h.act) {
        case Act::OpenProgram:
            if (const Program* p = store::programAt(h.i)) openPreview(*p, h.i, V::Menu);
            break;
        case Act::OpenPresetProgram: openPreview(presetProgram(h.i), -1, V::Menu); break;
        case Act::EditProgram:
            if (const Program* p = store::programAt(h.i)) openEditor(*p, h.i);
            break;
        case Act::DeleteProgram:
            if (confirmKind == (int)RK::SavedProgram && confirmIdx == h.i) {
                confirmKind = -1;
                message(i18n::pick("Program deleted", "Programma verwijderd"));
                if (store::deleteProgram(h.i) != store::Result::Ok) message(storeText(store::Result::WriteFailed));
            } else {
                confirmKind = (int)RK::SavedProgram;
                confirmIdx = h.i;
                confirmUntil = millis() + 4000;
            }
            break;
        case Act::CopyPresetProgram: {
            tmp = presetProgram(h.i);
            store::Result r = store::saveProgram(tmp);
            message(r == store::Result::Duplicate ? i18n::pick("Already in My programs", "Staat al in Mijn programma's") : storeText(r));
            break;
        }
        case Act::OpenExercise:
            if (const Exercise* e = store::libraryAt(h.i)) openPreview(singleProgram(*e), -1, V::Menu);
            break;
        case Act::OpenPresetExercise: openPreview(singleProgram(presetExercise(h.i)), -1, V::Menu); break;
        case Act::EditExercise:
            if (const Exercise* e = store::libraryAt(h.i)) {
                lib = *e;
                libSlot = h.i;
                editLib = true;
                libDirty = false;
                editTab = tabs::EditLength;
                view = V::EditStep;
                scroll = 0;
            }
            break;
        case Act::DeleteExercise:
            if (confirmKind == (int)RK::SavedExercise && confirmIdx == h.i) {
                confirmKind = -1;
                store::Result r = store::deleteExercise(h.i);
                message(r == store::Result::Ok ? i18n::pick("Exercise deleted", "Oefening verwijderd") : storeText(r));
            } else {
                confirmKind = (int)RK::SavedExercise;
                confirmIdx = h.i;
                confirmUntil = millis() + 4000;
            }
            break;
        case Act::CopyPresetExercise: {
            store::Result r = store::saveExercise(presetExercise(h.i));
            message(r == store::Result::Duplicate ? i18n::pick("Already in My exercises", "Staat al in Mijn oefeningen") : storeText(r));
            break;
        }
        case Act::LeadIn: work.leadIn = (uint8_t)h.i; break;
        case Act::SelStep: selectStep(h.i); break;
        case Act::SelGroup:
            selGroup = h.i;
            selStep = -1;
            break;
        case Act::Rename: startName(h.i == 1 ? NameFor::Step : NameFor::Program); break;
        case Act::StepEdit:
            stepIdx = h.i;
            editLib = false;
            editTab = tabs::EditLength;
            view = V::EditStep;
            scroll = 0;
            break;
        case Act::StepUp:
            if (moveStep(work, h.i, -1)) {
                selectStep(h.i - 1);
                workDirty = true;
            }
            break;
        case Act::StepDown:
            if (moveStep(work, h.i, 1)) {
                selectStep(h.i + 1);
                workDirty = true;
            }
            break;
        case Act::StepCopy:
            if (duplicateStep(work, h.i)) {
                selectStep(h.i + 1);
                workDirty = true;
            } else {
                message(errText(Err::TooManySteps));
            }
            break;
        case Act::StepDelete:
            if (removeStep(work, h.i)) {
                selectStep(work.stepCount ? std::min(h.i, work.stepCount - 1) : -1);
                workDirty = true;
            }
            break;
        case Act::GroupEdit:
            groupIdx = h.i;
            view = V::EditGroup;
            scroll = 0;
            break;
        case Act::PickNew:
            if (addStep(blankExercise())) {
                stepIdx = selStep;
                editLib = false;
                editTab = tabs::EditLength;
                view = V::EditStep;
                scroll = 0;
            }
            break;
        case Act::PickLib:
            if (const Exercise* e = store::libraryAt(h.i))
                if (addStep(*e)) view = V::EditProgram;
            scroll = 0;
            break;
        case Act::PickPreset:
            if (addStep(presetExercise(h.i))) view = V::EditProgram;
            scroll = 0;
            break;
        case Act::SetType: setType(h.i); break;
        case Act::SetPMetric: setMetric(false, h.i); break;
        case Act::SetSMetric: setMetric(true, h.i); break;
        case Act::OpenHistory:
            if (h.i >= 0 && h.i < histCount) {
                saved = training_history::load(hist[h.i].session);
                if (saved) {
                    view = V::Saved;
                    scroll = 0;
                } else {
                    message(i18n::pick("Could not read this training", "Deze training kon niet gelezen worden"));
                }
            }
            break;
        case Act::DeleteHistory:
            if (confirmKind == CONFIRM_HISTORY && confirmIdx == h.i) {
                confirmKind = -1;
                if (h.i >= 0 && h.i < histCount && training_history::erase(hist[h.i].session))
                    message(i18n::pick("Training results deleted", "Trainingsresultaten verwijderd"));
                else
                    message(i18n::pick("Could not delete", "Verwijderen mislukt"));
                histLoaded = false;
            } else {
                confirmKind = CONFIRM_HISTORY;
                confirmIdx = h.i;
                confirmUntil = millis() + 4000;
            }
            break;
        case Act::Tab:
            if (view == V::Menu) {
                menuTab = h.i;
                if (tabs::listsHistory(menuTab)) histLoaded = false;
            } else if (view == V::EditStep) editTab = tabs::clampTab(h.i, tabs::editorTabs(!editLib));
            scroll = 0;
            break;
        case Act::NewProgram: newProgram(); break;
        case Act::NewExercise: newExercise(); break;
        case Act::Adjust: adjust(h.i, h.j); break;
        case Act::SaveToLibrary: saveExerciseNow(*curExercise(), -1, false); break;
        default: break;
    }
    dirty = true;
}

V shown() {
    if (session::active()) return V::Live;
    if (session::finished()) return V::Results;
    return view;
}

}  // namespace

// ---- public ----------------------------------------------------------------

void begin(int x, int y, int w, int h) {
    X0 = x, Y0 = y, W = w, H = h;
    cv.setColorDepth(16);
    cv.setPsram(true);
    cv.createSprite(W, H);
}

void setColors(const Palette& colors) {
    c = colors;
    dirty = true;
}

void enter() {
    scroll = 0;
    histLoaded = false;
    dragging = false;
    confirmKind = -1;
    seenResult = -1;
    dirty = true;
}

void leave() {
    naming = false;
    dragging = false;
    confirmKind = -1;
}

bool live() { return session::active(); }

int tab() { return shown() == V::EditStep ? editTab : menuTab; }

bool back() {
    dirty = true;
    if (session::active() || session::finished()) return false;
    if (naming) {
        naming = false;
        return true;
    }
    switch (view) {
        case V::Menu: return false;
        case V::Preview: view = previewFrom; scroll = 0; return true;
        case V::Saved: view = V::Menu; scroll = 0; return true;
        case V::Pick: view = V::EditProgram; scroll = 0; return true;
        case V::EditGroup: view = V::EditProgram; scroll = 0; return true;
        case V::EditStep:
            if (editLib) {
                if (libDirty && millis() > discardUntil) {
                    discardUntil = millis() + 4000;
                    message(i18n::pick("Tap BACK again to discard your changes", "Tik nogmaals op TERUG om wijzigingen te verwerpen"));
                    return true;
                }
                libDirty = false;
                editLib = false;
                menuTab = tabs::MenuExercises;
                view = V::Menu;
            } else {
                view = V::EditProgram;
            }
            scroll = 0;
            return true;
        case V::EditProgram:
            if (workDirty && millis() > discardUntil) {
                discardUntil = millis() + 4000;
                message(i18n::pick("Tap BACK again to discard your changes", "Tik nogmaals op TERUG om wijzigingen te verwerpen"));
                return true;
            }
            workDirty = false;
            view = V::Menu;
            scroll = 0;
            return true;
        default: return false;
    }
}

void draw(bool force) {
    V now = shown();
    static V lastShown = V::Menu;
    if (now != lastShown) {  // the training ended by itself: show its results without waiting for a touch
        lastShown = now;
        dirty = true;
    }
    bool liveView = now == V::Live;
    if (confirmKind >= 0 && millis() > confirmUntil) {
        confirmKind = -1;
        dirty = true;
    }
    if (msg[0] && millis() > msgUntil) {
        msg[0] = 0;
        dirty = true;
    }
    if (!force && !dirty && !liveView) return;
    if (!force && liveView && millis() - lastDraw < FRAME_MS && !dirty) return;
    lastDraw = millis();
    dirty = false;
    hitCount = 0;
    topY = HEADER_H;

    if (naming) {
        header(i18n::pick("NAME", "NAAM"));
        body();
        osk::draw(cv, HEADER_H, c);
        fb::push(cv, X0, Y0);
        return;
    }
    switch (now) {
        case V::Menu: drawMenu(); break;
        case V::Preview: drawPreview(); break;
        case V::EditProgram: drawEditProgram(); break;
        case V::EditStep: drawEditStep(); break;
        case V::EditGroup: drawEditGroup(); break;
        case V::Pick: drawPick(); break;
        case V::Live: drawLive(); break;
        case V::Results: drawResultsLive(); break;
        case V::Saved: drawSaved(); break;
    }
    fb::push(cv, X0, Y0);
}

void tap(int x, int y) {
    x -= X0, y -= Y0;
    dirty = true;
    if (naming) {
        osk::Result r = osk::tap(x, y, W, HEADER_H);
        if (r == osk::Result::Save) finishName();
        else if (r == osk::Result::Cancel) naming = false;
        return;
    }
    for (int i = hitCount - 1; i >= 0; i--)
        if (hits[i].r.hit(x, y)) {
            Hit h = hits[i];
            perform(h);
            return;
        }
}

void dragStart(int x, int y) {
    (void)x;
    y -= Y0;
    dragY0 = y;
    scrollStart = scroll;
    dragging = !naming && y >= topY;
}

void dragMove(int x, int y) {
    (void)x;
    if (!dragging) return;
    y -= Y0;
    scroll = std::max(0, std::min(maxScroll(), scrollStart - (y - dragY0)));
    dirty = true;
}

void dragEnd(int x, int y) {
    dragMove(x, y);
    dragging = false;
}

// ---- bottom buttons --------------------------------------------------------

Button button(int i) {
    Button b;
    V now = shown();
    bool backLabel = i == 4;
    if (backLabel) {
        b.label = i18n::pick("BACK", "TERUG");
        b.enabled = true;
    }
    if (naming) return b;
    switch (now) {
        case V::Menu:
            break;
        case V::Preview:
            if (i == 0) b = {i18n::pick("ARM", "KLAARZETTEN"), true, true, false, 0};
            if (i == 3) b = {i18n::pick("EDIT", "BEWERK"), true, false, false, 0};
            break;
        case V::EditProgram:
            if (i == 0) b = {i18n::pick("SAVE", "OPSLAAN"), true, workDirty, false, 0};
            if (i == 1) b = {i18n::pick("ADD STEP", "STAP TOEVOEGEN"), work.stepCount < MAX_STEPS, false, false, 0};
            if (i == 2) {
                bool grouped = selGroup || (selStep >= 0 && work.steps[selStep].group);
                bool canGroup = selStep >= 0 && !work.steps[selStep].group && selStep + 1 < work.stepCount &&
                                !work.steps[selStep + 1].group && work.groupCount < MAX_GROUPS;
                if (grouped) b = {i18n::pick("UNGROUP", "GROEP OPHEFFEN"), true, false, false, 0};
                else if (canGroup) b = {i18n::pick("GROUP + NEXT", "GROEP + VOLGENDE"), true, false, false, 0};
            }
            if (i == 3) b = {i18n::pick("PREVIEW", "VOORBEELD"), work.stepCount > 0, false, false, 0};
            break;
        case V::EditStep:
            if (editLib) {
                if (i == 0) b = {i18n::pick("SAVE", "OPSLAAN"), true, libDirty, false, 0};
            } else if (i == 0) {
                b = {i18n::pick("DONE", "KLAAR"), true, true, false, 0};
            }
            break;
        case V::EditGroup:
            if (i == 0) b = {i18n::pick("DONE", "KLAAR"), true, true, false, 0};
            break;
        case V::Live:
            b = Button{};
            if (i == 0) b = {"STOP", true, false, true, CONFIRM_STOP_ID};
            if (i == 4) b = {i18n::pick("BACK", "TERUG"), true, false, false, 0};
            break;
        case V::Results:
            if (i == 0) b = {i18n::pick("DONE", "KLAAR"), true, true, false, 0};
            break;
        case V::Saved: break;
        default: break;
    }
    return b;
}

void buttonTap(int i) {
    dirty = true;
    V now = shown();
    if (naming) return;
    switch (now) {
        case V::Menu: break;
        case V::Preview:
            if (i == 0) arm();
            else if (i == 3) {
                if (workSlot >= 0) {
                    openEditor(work, workSlot);
                } else {
                    Program copy = work;
                    openEditor(copy, -1);
                    workDirty = true;
                }
            }
            break;
        case V::EditProgram:
            if (i == 0) saveProgramNow();
            else if (i == 1 && work.stepCount < MAX_STEPS) {
                view = V::Pick;
                scroll = 0;
            } else if (i == 2) {
                if (selGroup) {
                    ungroup(work, selGroup);
                    selGroup = 0;
                    workDirty = true;
                } else if (selStep >= 0 && work.steps[selStep].group) {
                    ungroup(work, work.steps[selStep].group);
                    workDirty = true;
                } else if (selStep >= 0 && groupSteps(work, selStep, 2, 2)) {
                    workDirty = true;
                }
            } else if (i == 3 && work.stepCount > 0) {
                Program copy = work;
                normalizeProgram(copy);
                Err e = validateProgram(copy);
                if (e != Err::Ok && e != Err::BadName) {
                    message(errText(e));
                } else {
                    openPreview(copy, workSlot, V::EditProgram);
                }
            }
            break;
        case V::EditStep:
            if (i == 0) {
                if (editLib) saveExerciseNow(lib, libSlot, true);
                else {
                    view = V::EditProgram;
                    scroll = 0;
                }
            }
            break;
        case V::EditGroup:
            if (i == 0) {
                view = V::EditProgram;
                scroll = 0;
            }
            break;
        case V::Results:
            if (i == 0) {
                session::dismiss();
                histLoaded = false;
                view = V::Menu;
                scroll = 0;
            }
            break;
        case V::Live:
            if (i == 0) session::cancel();
            break;
        default: break;
    }
}

}  // namespace trainingui
