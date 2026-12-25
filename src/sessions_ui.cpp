#include "sessions_ui.h"

#include <M5Unified.h>
#include <math.h>

#include <algorithm>

#include "cloud.h"
#include "display_fb.h"
#include "i18n.h"
#include "icons.h"
#include "keyboard.h"
#include "map_data.h"
#include "map_view.h"
#include "net.h"
#include "press_feedback.h"
#include "recordings.h"
#include "review.h"
#include "settings.h"

namespace sessionsui {
namespace {

constexpr int HEADER_H = 52;
// Rows as on the Settings screen: 90 px, with right-aligned 74 px icon buttons.
constexpr int ROW_H = 90;
constexpr int BTN_W = 74, BTN2_X = 1280 - 20 - BTN_W, BTN1_X = BTN2_X - 16 - BTN_W, BTN0_X = BTN1_X - 16 - BTN_W;
constexpr int REV_MAP_W = 760;
constexpr uint32_t FRAME_MS = 100;

int X0, Y0, W, H;
M5Canvas cv(&M5.Display);
Palette c;
bool dirty = true;
uint32_t lastDraw = 0;
uint32_t lastSig = 0;

char msg[80] = "";
uint32_t msgUntil = 0;

int scroll = 0, scrollStart = 0;
int confirmIdx = -1;
uint32_t confirmUntil = 0;

bool editingName = false;
int editNumber = 0;

bool bulkOpen = false;
bool bulkStopping = false;

using session_sync::StravaState;
bool stravaOpen = false;
recordings::Info selected{};
bool refreshOnEntry = false, checkedAthlete = false, sending = false;
uint32_t lastHistory = 0, confirmGeneration = 0;

int reviewNumber = -1;
const char* revError = nullptr;
M5Canvas revMap(&cv);
double revLat = 0, revLon = 0;
float revMpp = 2;

enum class Drag { None, Scroll, Pan } drag = Drag::None;
int dragX0, dragY0;
double dragLat0, dragLon0;

struct Rect {
    int x, y, w, h;
    bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

int bodyH() { return H - HEADER_H; }

Rect refreshBtn() { return {W - 388, 6, 162, HEADER_H - 12}; }
Rect stravaBack() { return {24, H - 84, 204, 62}; }
Rect stravaCheck() { return {244, H - 84, 316, 62}; }
Rect stravaSend() { return {W - 384, H - 84, 360, 62}; }

void drawBulkBtn(Rect r, const char* text, bool primary, bool enabled);

void message(const char* text) {
    strlcpy(msg, text, sizeof(msg));
    msgUntil = millis() + 4000;
    dirty = true;
}

void button(const Rect& r, const char* label, bool lit = false, uint16_t fill = 0) {
    uint16_t bg = lit ? c.accent : fill ? fill : c.btn;
    int rad = r.h >= 60 ? 16 : 12;
    cv.fillRoundRect(r.x, r.y, r.w, r.h, rad, bg);
    cv.drawRoundRect(r.x, r.y, r.w, r.h, rad, c.dim);
    cv.setTextSize(1);
    cv.setFont(&fonts::FreeSansBold18pt7b);
    if (r.h < 60 || cv.textWidth(label) > r.w - 12) cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextDatum(middle_center);
    cv.setTextColor(lit || fill ? c.bg : c.btnText);
    cv.drawString(label, r.x + r.w / 2, r.y + r.h / 2);
    press::outline(cv, r.x, r.y, r.w, r.h, rad);
}

void iconButton(const Rect& r, icons::Icon icon, uint16_t fill = 0) {
    uint16_t bg = fill ? fill : c.btn;
    cv.fillSmoothRoundRect(r.x, r.y, r.w, r.h, 16, bg);
    icons::draw(cv, icon, r.x + r.w / 2, r.y + r.h / 2, 36, fill ? c.bg : c.btnText, bg);
    press::outline(cv, r.x, r.y, r.w, r.h, 16);
}

void fmtBytes(char* out, size_t n, uint32_t b) {
    if (b >= 1024 * 1024) snprintf(out, n, "%.1f MB", b / 1048576.0);
    else snprintf(out, n, "%u KB", (unsigned)((b + 512) / 1024));
}

void fmtDuration(char* out, size_t n, float s) {
    int t = (int)s;
    if (t >= 3600) snprintf(out, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else snprintf(out, n, "%d:%02d", t / 60, t % 60);
}

void fmtSplit(char* out, size_t n, float s) {
    if (s <= 0) snprintf(out, n, "--");
    else snprintf(out, n, "%d:%04.1f", (int)s / 60, fmodf(s, 60));
}

// ---- header ----------------------------------------------------------------

void drawHeader() {
    cv.fillRect(0, 0, W, HEADER_H, c.bg);
    cv.drawFastHLine(0, HEADER_H - 1, W, c.dim);
    cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextSize(1);
    cv.setTextDatum(middle_left);
    cv.setTextColor(c.label);
    char title[32];
    if (stravaOpen) snprintf(title, sizeof(title), "Strava");
    else if (editingName) snprintf(title, sizeof(title), "%s", i18n::pick("RENAME RECORDING", "OPNAME HERNOEMEN"));
    else if (bulkOpen) snprintf(title, sizeof(title), "%s", i18n::pick("BULK UPLOAD", "ALLES UPLOADEN"));
    else if (reviewNumber >= 0) snprintf(title, sizeof(title), "%s", i18n::pick("SESSION", "SESSIE"));
    else snprintf(title, sizeof(title), i18n::pick("RECORDINGS (%d)", "OPNAMES (%d)"), recordings::count());
    cv.drawString(title, 20, HEADER_H / 2);
    if (stravaOpen) return;

    int upNum = cloud::uploadingNumber();
    if (upNum >= 0) {
        char upMsg[64];
        snprintf(upMsg, sizeof(upMsg), i18n::pick("Uploading S%04d... %d%%", "S%04d uploaden... %d%%"), upNum, cloud::progressPct());
        cv.setTextDatum(middle_center);
        cv.setTextColor(c.accent);
        cv.drawString(upMsg, W / 2, HEADER_H / 2);
    } else if (millis() < msgUntil) {
        cv.setTextDatum(middle_center);
        cv.setTextColor(c.warn);
        cv.drawString(msg, W / 2, HEADER_H / 2);
    } else {
        char cmsg[96];
        bool cerr = false;
        cloud::status(cmsg, sizeof(cmsg), cerr);
        if (cmsg[0] && reviewNumber < 0 && !editingName && !bulkOpen) {
            cv.setClipRect(244, 0, W - 648, HEADER_H);
            cv.setTextDatum(middle_center);
            cv.setTextColor(cerr ? c.warn : c.ok);
            cv.drawString(cmsg, (W - 160) / 2, HEADER_H / 2);
            cv.clearClipRect();
        }
    }
    if (reviewNumber < 0 && !editingName && !bulkOpen) {
        if (cloud::isSignedIn()) {
            drawBulkBtn(refreshBtn(), i18n::tr(i18n::StravaRefresh), false, !cloud::busy());
            Rect b = {W - 210, 6, 194, HEADER_H - 12};
            cv.fillRoundRect(b.x, b.y, b.w, b.h, 10, c.accent);
            cv.setFont(&fonts::FreeSansBold12pt7b);
            cv.setTextDatum(middle_center);
            cv.setTextColor(c.bg);
            cv.drawString(i18n::pick("UPLOAD ALL", "UPLOAD ALLES"), b.x + b.w / 2, b.y + b.h / 2);
        } else {
            cv.setFont(&fonts::FreeSans12pt7b);
            cv.setTextDatum(middle_right);
            cv.setTextColor(c.label);
            cv.drawString(i18n::pick("Sign in: Settings -> ACCOUNT", "Inloggen: Instellingen -> ACCOUNT"), W - 20, HEADER_H / 2);
        }
    }
}

// ---- list ------------------------------------------------------------------

int rows() { return std::max(1, recordings::count()); }
int maxScroll() { return std::max(0, rows() * ROW_H - bodyH()); }
Rect deleteBtn(int row) { return {BTN2_X, HEADER_H + row * ROW_H - scroll + (ROW_H - BTN_W) / 2, BTN_W, BTN_W}; }
Rect renameBtn(int row) { return {BTN1_X, HEADER_H + row * ROW_H - scroll + (ROW_H - BTN_W) / 2, BTN_W, BTN_W}; }
Rect uploadBtn(int row) { return {BTN0_X, HEADER_H + row * ROW_H - scroll + (ROW_H - BTN_W) / 2, BTN_W, BTN_W}; }
Rect stravaBtn(int row) { return {BTN0_X - 228, uploadBtn(row).y, 212, BTN_W}; }

const char* stateText(StravaState state) {
    switch (state) {
        case StravaState::Queued: return i18n::tr(i18n::StravaQueued);
        case StravaState::Processing: return i18n::tr(i18n::StravaProcessing);
        case StravaState::Uploaded: return i18n::tr(i18n::StravaUploaded);
        case StravaState::Error: return i18n::tr(i18n::StravaError);
        case StravaState::Review: return i18n::tr(i18n::StravaReview);
        case StravaState::Conflict: return i18n::tr(i18n::StravaConflict);
        default: return "";
    }
}

void drawStravaBtn(int row, StravaState state) {
    Rect r = stravaBtn(row);
    bool done = state == StravaState::Uploaded;
    uint16_t bg = done ? c.ok : c.btn;
    cv.fillSmoothRoundRect(r.x, r.y, r.w, r.h, 16, bg);
    cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextDatum(middle_center);
    cv.setTextColor(done ? c.bg : c.btnText);
    const char* caption = stateText(state);
    cv.drawString("Strava", r.x + r.w / 2 - (done ? 16 : 0), r.y + (done || !*caption ? 37 : 24));
    if (done) icons::draw(cv, icons::Icon::Check, r.x + r.w - 44, r.y + 37, 30, c.bg, bg);
    else if (*caption) {
        cv.setFont(&fonts::FreeSans9pt7b);
        cv.setTextColor(session_sync::inProgress(state) ? c.accent : c.warn);
        cv.drawString(caption, r.x + r.w / 2, r.y + 53);
    }
    press::outline(cv, r.x, r.y, r.w, r.h, 16);
}

void refreshHistory() {
    refreshOnEntry = false;
    lastHistory = millis();
    checkedAthlete = false;
    confirmGeneration = 0;
    sending = false;
    if (!cloud::isSignedIn()) message(i18n::pick("Sign in under Settings -> ACCOUNT first", "Log eerst in onder Instellingen -> ACCOUNT"));
    else if (!net::connected() && !net::hasStoredNetwork()) message(i18n::pick("Set up Wi-Fi under Settings -> WI-FI first", "Stel eerst Wi-Fi in onder Instellingen -> WI-FI"));
    else checkedAthlete = cloud::refreshStravaHistory();
    dirty = true;
}

void drawList() {
    cv.fillRect(0, HEADER_H, W, bodyH(), c.bg);
    if (confirmIdx >= 0 && millis() > confirmUntil) confirmIdx = -1;
    cv.setClipRect(0, HEADER_H, W, bodyH());
    if (!recordings::count()) {
        cv.setFont(&fonts::FreeSans12pt7b);
        cv.setTextColor(c.label);
        cv.setTextDatum(middle_left);
        cv.drawString(i18n::pick("No recordings yet. Press START on the main screen to record a session.",
                                 "Nog geen opnames. Druk op START op het hoofdscherm om een sessie op te nemen."),
                      24, HEADER_H + ROW_H / 2);
    }
    for (int r = 0; r < recordings::count(); r++) {
        int y = HEADER_H + r * ROW_H - scroll;
        if (y + ROW_H < HEADER_H || y > H) continue;
        recordings::Info ri;
        if (!recordings::get(r, ri)) continue;
        char a[64], b[96];
        bool confirm = r == confirmIdx;
        cv.setTextDatum(middle_left);
        cv.setFont(&fonts::FreeSansBold18pt7b);
        cv.setTextColor(c.fg);
        if (ri.label[0]) snprintf(a, sizeof(a), "%s", ri.label);
        else snprintf(a, sizeof(a), i18n::pick("Session %d", "Sessie %d"), ri.number);
        cv.drawString(a, 24, y + 30);
        cv.setFont(&fonts::FreeSans12pt7b);
        if (confirm) {
            cv.setTextColor(c.warn);
            snprintf(b, sizeof(b), "%s", i18n::pick("Tap the red button again to delete this session",
                                                    "Tik nogmaals op de rode knop om deze sessie te verwijderen"));
        } else {
            char size[16], dur[16] = "";
            fmtBytes(size, sizeof(size), ri.bytes);
            if (ri.durationS > 0) fmtDuration(dur, sizeof(dur), ri.durationS);
            cv.setTextColor(c.label);
            snprintf(b, sizeof(b), "S%04d   %s%s%s   %s", ri.number, ri.start, ri.start[0] ? "   " : "", dur, size);
        }
        cv.drawString(b, 24, y + 66);
        cv.drawFastHLine(0, y + ROW_H - 1, W, c.dim);
        bool uploading = cloud::uploadingNumber() == ri.number;
        bool stored = false;
        auto state = cloud::stravaSession(ri.number, ri.startUtc, nullptr, 0, &stored);
        drawStravaBtn(r, state);
        bool done = stored || cloud::isUploaded(ri.number);
        iconButton(uploadBtn(r), done && !uploading ? icons::Icon::Check : icons::Icon::Upload,
                   uploading ? c.accent : (done ? c.ok : 0));
        iconButton(renameBtn(r), icons::Icon::Pencil);
        iconButton(deleteBtn(r), icons::Icon::Trash, confirm ? c.warn : 0);
    }
    cv.clearClipRect();
    int ms = maxScroll();
    if (ms > 0) {
        int bh = bodyH() * bodyH() / (rows() * ROW_H);
        int by = HEADER_H + (bodyH() - bh) * scroll / ms;
        cv.fillRect(W - 6, by, 4, bh, c.dim);
    }
}

void openReview(int number);

void tapList(int x, int y) {
    if (y < HEADER_H) {
        Rect b = {W - 210, 6, 194, HEADER_H - 12};
        if (cloud::isSignedIn() && refreshBtn().hit(x, y) && !cloud::busy()) refreshHistory();
        if (cloud::isSignedIn() && b.hit(x, y)) {
            if (cloud::busy()) message(i18n::pick("Wait for the current transfer to finish", "Wacht tot de huidige overdracht klaar is"));
            else if (!net::connected() && !net::hasStoredNetwork()) {
                message(i18n::pick("Set up Wi-Fi under Settings -> WI-FI first",
                                   "Stel eerst Wi-Fi in onder Instellingen -> WI-FI"));
            } else {
                bulkOpen = true;
                bulkStopping = false;
                if (!cloud::busy()) cloud::checkSessions();
                dirty = true;
            }
        }
        return;
    }
    for (int r = 0; r < recordings::count(); r++) {
        int ry = HEADER_H + r * ROW_H - scroll;
        if (y < ry || y >= ry + ROW_H) continue;
        recordings::Info ri;
        if (!recordings::get(r, ri)) return;
        if (cloud::busy() && (renameBtn(r).hit(x, y) || deleteBtn(r).hit(x, y) || stravaBtn(r).hit(x, y))) {
            confirmIdx = -1;
            message(i18n::pick("Wait for the current transfer to finish",
                               "Wacht tot de huidige overdracht klaar is"));
        } else if (stravaBtn(r).hit(x, y)) {
            confirmIdx = -1;
            if (ri.ambiguous) message(i18n::tr(i18n::StravaConflict));
            else {
                selected = ri;
                refreshHistory();
                stravaOpen = checkedAthlete;
            }
        } else if (uploadBtn(r).hit(x, y)) {
            confirmIdx = -1;
            if (!cloud::isSignedIn()) {
                message(i18n::pick("Sign in under Settings -> ACCOUNT first",
                                   "Log eerst in onder Instellingen -> ACCOUNT"));
            } else if (!net::connected() && !net::hasStoredNetwork()) {
                message(i18n::pick("Connect Wi-Fi under Settings -> WIFI first",
                                   "Verbind eerst Wi-Fi onder Instellingen -> WI-FI"));
            } else if (!cloud::uploadSession(ri.number)) {
                message(i18n::pick("Another upload is already running",
                                   "Er loopt al een andere upload"));
            }
        } else if (renameBtn(r).hit(x, y)) {
            editingName = true;
            editNumber = ri.number;
            osk::start(ri.label, recordings::MAX_LABEL);
            confirmIdx = -1;
        } else if (deleteBtn(r).hit(x, y)) {
            if (confirmIdx == r && millis() < confirmUntil) {
                confirmIdx = -1;
                if (!recordings::remove(ri.number))
                    message(i18n::pick("could not delete (recording in progress?)",
                                       "kon niet verwijderen (opname bezig?)"));
                else cloud::forgetSession(ri.number);
                scroll = std::min(scroll, maxScroll());
            } else {
                confirmIdx = r;
                confirmUntil = millis() + 4000;
            }
        } else if (x < stravaBtn(r).x) {
            openReview(ri.number);
        }
        dirty = true;
        return;
    }
}

// ---- send one recording ----------------------------------------------------

void drawStrava() {
    cv.fillRect(0, HEADER_H, W, bodyH(), c.bg);
    uint32_t generation = cloud::generation();
    bool busy = cloud::busy();
    bool stored = false, error = false;
    char line[208], detail[96], status[96];
    auto state = cloud::stravaSession(selected.number, selected.startUtc, detail, sizeof(detail), &stored);
    auto info = cloud::stravaInfo();
    cloud::status(status, sizeof(status), error);
    bool linked = info.linked && info.athlete[0] && checkedAthlete && state != StravaState::Unknown;
    bool eligible = stored || (selected.startUtc && selected.uploadable());
    bool allow = !busy && linked && eligible && (state == StravaState::Idle || state == StravaState::Error);
    confirmGeneration = allow ? generation : 0;

    auto text = [&](int y, const char* value, uint16_t color, bool bold = false) {
        cv.setTextDatum(middle_left);
        cv.setFont(bold ? &fonts::FreeSansBold18pt7b : &fonts::FreeSans12pt7b);
        if (cv.textWidth(value) > W - 64) cv.setFont(&fonts::FreeSans12pt7b);
        if (cv.textWidth(value) > W - 64) cv.setFont(&fonts::FreeSans9pt7b);
        cv.setTextColor(color);
        cv.drawString(value, 32, y);
    };
    snprintf(line, sizeof(line), "S%04d   %s   %s", selected.number, selected.start, selected.label);
    text(94, line, c.fg, true);
    cloud::email(line, sizeof(line));
    text(138, line, c.label);
    if (linked) {
        snprintf(line, sizeof(line), i18n::tr(i18n::StravaAthlete), info.athlete);
        text(201, line, c.fg, true);
    }
    if (busy) {
        if (cloud::uploadingNumber() == selected.number) {
            int pct = cloud::progressPct();
            snprintf(line, sizeof(line), i18n::tr(i18n::StravaUploading), selected.number, pct);
            text(272, line, c.accent, true);
            cv.fillRoundRect(32, 316, W - 64, 12, 6, c.btn);
            if (pct) cv.fillRoundRect(32, 316, (W - 64) * pct / 100, 12, 6, c.accent);
        } else text(272, i18n::tr(sending ? i18n::StravaWorking : i18n::StravaChecking), c.accent, true);
    } else if (!checkedAthlete || state == StravaState::Unknown) {
        text(272, millis() < msgUntil ? msg : error ? status : i18n::tr(i18n::StravaCheck), c.warn);
    } else if (!linked) text(272, i18n::tr(i18n::StravaSetup), c.warn);
    else {
        if (state != StravaState::Idle) {
            text(264, stateText(state), state == StravaState::Uploaded ? c.ok :
                 session_sync::inProgress(state) ? c.accent : c.warn, true);
            text(306, detail, c.label);
        } else if (!eligible) text(264, i18n::tr(i18n::StravaNeedsData), c.warn);
        else if (!stored) text(264, i18n::tr(i18n::StravaFromCard), c.label);
        else text(264, detail, c.label);
        if (allow) {
            text(367, i18n::tr(i18n::StravaManual), c.fg);
            text(407, i18n::tr(i18n::StravaVisibility), c.label);
        }
    }
    drawBulkBtn(stravaBack(), i18n::tr(allow ? i18n::StravaCancel : i18n::StravaBack), false, true);
    drawBulkBtn(stravaCheck(), i18n::tr(i18n::StravaCheck), false, !busy);
    if (allow) drawBulkBtn(stravaSend(), i18n::tr(i18n::StravaSend), true, true);
}

void tapStrava(int x, int y) {
    if (stravaBack().hit(x, y)) stravaOpen = false;
    else if (!cloud::busy() && stravaCheck().hit(x, y)) refreshHistory();
    else if (confirmGeneration && stravaSend().hit(x, y)) {
        sending = cloud::sendToStrava(selected.number, selected.startUtc, confirmGeneration);
        confirmGeneration = 0;
        if (!sending) checkedAthlete = false;
        lastHistory = millis();
    }
    dirty = true;
}

// ---- review ----------------------------------------------------------------

void fitReview() {
    double s, w, n, e;
    if (!review::trackBounds(s, w, n, e)) return;
    revLat = (s + n) / 2;
    revLon = (w + e) / 2;
    double wm = (e - w) * 111320.0 * cos(revLat * M_PI / 180.0), hm = (n - s) * 111320.0;
    revMpp = (float)std::max(0.5, std::max(wm / (REV_MAP_W - 80), hm / (bodyH() - 80)));
}

void openReview(int number) {
    revError = nullptr;
    reviewNumber = number;
    if (!review::load(number)) {
        revError = i18n::pick("This recording has no data.", "Deze opname heeft geen gegevens.");
    } else if (review::summary().hasGps) {
        fitReview();
        mapdata::update(revLat, revLon, true);  // the map file covering the track, if any
        if (!revMap.getBuffer()) {
            revMap.setColorDepth(16);
            revMap.setPsram(true);
            revMap.createSprite(REV_MAP_W, bodyH());
        }
    }
    dirty = true;
}

void closeReview() {
    reviewNumber = -1;
    review::unload();
    revMap.deleteSprite();
    dirty = true;
}

// Time-series graph: x = session time, y = value; `invert` puts small values at the top (splits).
void drawGraph(int x, int y, int w, int h, const char* title, float lo, float hi, bool invert,
               float (*value)(int), uint16_t color, const char* loText, const char* hiText) {
    cv.drawRect(x, y, w, h, c.dim);
    int n = review::count();
    float t1 = n ? std::max(1.0f, review::elapsed(n - 1)) : 1;
    int px = -1, py = 0;
    float pt = 0;
    for (int i = 0; i < n; i++) {
        float v = value(i);
        float t = review::elapsed(i);
        int sx = x + (int)(t / t1 * (w - 1));
        if (v <= 0) {
            px = -1;
            continue;
        }
        float f = std::max(0.0f, std::min(1.0f, (v - lo) / (hi - lo)));
        int sy = invert ? y + 3 + (int)(f * (h - 7)) : y + h - 4 - (int)(f * (h - 7));
        if (px >= 0 && t - pt <= 5) {
            cv.drawLine(px, py, sx, sy, color);
            cv.drawLine(px, py + 1, sx, sy + 1, color);
        } else {
            cv.fillRect(sx, sy, 2, 2, color);
        }
        px = sx;
        py = sy;
        pt = t;
    }
    cv.setFont(&fonts::FreeSansBold9pt7b);
    cv.setTextColor(c.label);
    cv.setTextDatum(top_left);
    cv.drawString(title, x + 6, y + 4);
    cv.setFont(&fonts::FreeSans9pt7b);
    cv.setTextDatum(top_right);
    cv.drawString(invert ? loText : hiText, x + w - 6, y + 4);
    cv.setTextDatum(bottom_right);
    cv.drawString(invert ? hiText : loText, x + w - 6, y + h - 4);
}

float splitAt(int i) { return review::split(i); }
float rateAt(int i) { return review::rate(i); }
float hrAt(int i) { return review::hr(i); }

// The graphs that have data, stacked in the given box.
void drawGraphs(int x, int y, int w, int h) {
    const review::Summary& s = review::summary();
    bool hasHr = s.avgHr > 0;
    int count = (s.hasGps ? 1 : 0) + 1 + (hasHr ? 1 : 0);
    int gap = 8, gh = (h - (count - 1) * gap) / count;
    if (s.hasGps) {
        drawGraph(x, y, w, gh, "SPLIT /500m", 100, 200, true, splitAt, c.accent, "1:40", "3:20");
        y += gh + gap;
    }
    drawGraph(x, y, w, gh, i18n::pick("RATE spm", "TEMPO spm"), 14, 40, false, rateAt, c.ok, "14", "40");
    y += gh + gap;
    if (hasHr) {
        float lo = 1000;
        for (int i = 0; i < review::count(); i++)
            if (review::hr(i) > 0) lo = std::min(lo, review::hr(i));
        int l = std::max(30, ((int)lo - 10) / 10 * 10), hi = (s.maxHr + 19) / 10 * 10;
        char loText[8], hiText[8];
        snprintf(loText, sizeof(loText), "%d", l);
        snprintf(hiText, sizeof(hiText), "%d", hi);
        drawGraph(x, y, w, gh, i18n::pick("HEART RATE bpm", "HARTSLAG bpm"), l, hi, false, hrAt, c.warn, loText, hiText);
    }
}

void drawLegend() {
    float slow, fast;
    review::speedScale(slow, fast);
    char a[16], b[16];
    int lx = 12, ly = HEADER_H + 12;
    cv.fillRoundRect(lx, ly, 300, 46, 8, TFT_WHITE);
    for (int i = 0; i < 160; i++) {
        float t = i / 159.0f;
        uint8_t r = t < 0.5f ? 230 : (uint8_t)(230 * (1 - t) * 2);
        uint8_t g = t < 0.5f ? (uint8_t)(200 * t * 2) : 200;
        cv.drawFastVLine(lx + 70 + i, ly + 10, 14, lgfx::color565(r, g, 20));
    }
    cv.setFont(&fonts::FreeSans9pt7b);
    cv.setTextColor(TFT_BLACK);
    fmtSplit(a, sizeof(a), slow > 0 ? 500 / slow : 0);
    fmtSplit(b, sizeof(b), fast > 0 ? 500 / fast : 0);
    cv.setTextDatum(middle_left);
    cv.drawString(i18n::pick("slow", "traag"), lx + 10, ly + 17);
    cv.drawString(i18n::pick("fast", "snel"), lx + 236, ly + 17);
    cv.setTextDatum(top_center);
    cv.drawString(a, lx + 70, ly + 27);
    cv.drawString(b, lx + 230, ly + 27);
}

void drawReview() {
    cv.fillRect(0, HEADER_H, W, bodyH(), c.bg);
    if (revError) {
        cv.setFont(&fonts::FreeSansBold12pt7b);
        cv.setTextColor(c.label);
        cv.setTextDatum(middle_center);
        cv.drawString(revError, W / 2, HEADER_H + bodyH() / 2);
        return;
    }
    const review::Summary& s = review::summary();

    // Left: the track on the map, or without GPS the graphs.
    if (s.hasGps) {
        mapview::View v;
        v.lat = revLat;
        v.lon = revLon;
        v.haveFix = true;
        v.metersPerPixel = revMpp;
        v.trackLat = review::trackLat();
        v.trackLon = review::trackLon();
        v.trackColor = review::trackColor();
        v.trackCount = review::trackCount();
        v.day = settings::get().dayTheme;
        mapview::render(revMap, v);
        int x, y, w, h;
        if (mapview::zoomInRect(revMap, x, y, w, h)) press::outline(revMap, x, y, w, h, 12, HEADER_H);
        if (mapview::zoomOutRect(revMap, x, y, w, h)) press::outline(revMap, x, y, w, h, 12, HEADER_H);
        revMap.pushSprite(0, HEADER_H);
        drawLegend();
    } else {
        cv.setFont(&fonts::FreeSansBold12pt7b);
        cv.setTextColor(c.warn);
        cv.setTextDatum(top_left);
        cv.drawString(i18n::pick("No GPS fix in this session: no track, distance or split.",
                                 "Geen GPS-fix in deze sessie: geen spoor, afstand of split."),
                      16, HEADER_H + 14);
        drawGraphs(16, HEADER_H + 50, REV_MAP_W - 32, bodyH() - 62);
    }

    // Right: title and totals.
    int px = REV_MAP_W + 20;
    char a[48], b[48];
    cv.setTextDatum(top_left);
    cv.setFont(&fonts::FreeSansBold18pt7b);
    cv.setTextColor(c.fg);
    if (s.label[0]) snprintf(a, sizeof(a), "%s", s.label);
    else snprintf(a, sizeof(a), i18n::pick("Session %d", "Sessie %d"), s.number);
    cv.drawString(a, px, HEADER_H + 10);
    cv.setFont(&fonts::FreeSans12pt7b);
    cv.setTextColor(c.label);
    snprintf(b, sizeof(b), "S%04d   %s", s.number, s.start);
    cv.drawString(b, px, HEADER_H + 50);

    char dist[16], dur[16], avg[16], best[16], rate[16], strokes[16], laps[16], dps[16], vmax[16], hrAvg[16],
        hrMax[16], hrBoth[24];
    snprintf(dist, sizeof(dist), "%.0f m", s.distanceM);
    fmtDuration(dur, sizeof(dur), s.durationS);
    fmtSplit(avg, sizeof(avg), s.avgSplitS);
    fmtSplit(best, sizeof(best), s.best500S);
    if (s.avgRate > 0) snprintf(rate, sizeof(rate), "%.1f", s.avgRate);
    else snprintf(rate, sizeof(rate), "--");
    snprintf(strokes, sizeof(strokes), "%d", s.strokes);
    snprintf(laps, sizeof(laps), "%d", s.laps);
    if (s.avgDps > 0) snprintf(dps, sizeof(dps), "%.1f m", s.avgDps);
    else snprintf(dps, sizeof(dps), "--");
    snprintf(vmax, sizeof(vmax), "%.1f m/s", s.maxSpeed);
    snprintf(hrAvg, sizeof(hrAvg), "%.0f", s.avgHr);
    snprintf(hrMax, sizeof(hrMax), "%d", s.maxHr);
    snprintf(hrBoth, sizeof(hrBoth), "%.0f / %d", s.avgHr, s.maxHr);

    const char* labels[10];
    const char* values[10];
    int n = 0;
    auto add = [&](const char* l, const char* v) {
        labels[n] = l;
        values[n++] = v;
    };
    if (s.hasGps) {
        add(i18n::pick("DISTANCE", "AFSTAND"), dist);
        add(i18n::pick("TIME", "TIJD"), dur);
        add(i18n::pick("AVG SPLIT", "GEM SPLIT"), avg);
        add(i18n::pick("BEST 500 M", "BESTE 500 M"), best);
        add(i18n::pick("AVG RATE", "GEM TEMPO"), rate);
        add(i18n::pick("STROKES", "SLAGEN"), strokes);
        add(i18n::pick("DIST/STROKE", "M / SLAG"), dps);
        add(i18n::pick("MAX SPEED", "MAX SNELH"), vmax);
        if (s.avgHr > 0) add(i18n::pick("HR AVG / MAX", "HS GEM / MAX"), hrBoth);
    } else {
        add(i18n::pick("TIME", "TIJD"), dur);
        add(i18n::pick("AVG RATE", "GEM TEMPO"), rate);
        add(i18n::pick("STROKES", "SLAGEN"), strokes);
        add(i18n::pick("LAPS", "RONDEN"), laps);
        if (s.avgHr > 0) {
            add(i18n::pick("AVG HR", "GEM HS"), hrAvg);
            add(i18n::pick("MAX HR", "MAX HS"), hrMax);
        }
    }
    for (int i = 0; i < n; i++) {
        int cx = px + (i % 3) * 162, cy = HEADER_H + 86 + (i / 3) * 50;
        cv.setFont(&fonts::FreeSans9pt7b);
        cv.setTextColor(c.label);
        cv.drawString(labels[i], cx, cy);
        cv.setFont(&fonts::FreeSansBold12pt7b);
        cv.setTextColor(c.fg);
        cv.drawString(values[i], cx, cy + 18);
    }

    if (s.hasGps) {
        int gy = HEADER_H + 86 + (n + 2) / 3 * 50 + 6;
        drawGraphs(px, gy, W - px - 16, H - gy - 10);
    }
}

void tapReview(int x, int y) {
    if (revError || !review::summary().hasGps || x >= REV_MAP_W || y < HEADER_H) return;
    int bx, by, bw, bh;
    int mx = x, my = y - HEADER_H;
    if (mapview::zoomInRect(revMap, bx, by, bw, bh) && mx >= bx && mx < bx + bw && my >= by && my < by + bh) {
        revMpp = std::max(0.25f, revMpp / 1.6f);
    } else if (mapview::zoomOutRect(revMap, bx, by, bw, bh) && mx >= bx && mx < bx + bw && my >= by &&
               my < by + bh) {
        revMpp = std::min(50.0f, revMpp * 1.6f);
    } else {
        fitReview();
    }
    dirty = true;
}

// ---- rename ----------------------------------------------------------------

void tapKeyboard(int x, int y) {
    osk::Result r = osk::tap(x, y, W, HEADER_H);
    if (r == osk::Result::Save) {
        bool ok = recordings::rename(editNumber, osk::text());
        message(ok ? i18n::pick("recording renamed", "opname hernoemd")
                   : i18n::pick("could not rename (recording in progress?)", "kon niet hernoemen (opname bezig?)"));
        editingName = false;
    } else if (r == osk::Result::Cancel) {
        editingName = false;
    }
    dirty = true;
}

// ---- bulk upload & crew/boat picker ----------------------------------------

struct ChipHit {
    Rect r;
    int kind;  // 0 = team, 1 = boat, 2 = member
    int id;
    int clubId;
};
constexpr int MAX_CHIPS = 64;
ChipHit chips[MAX_CHIPS];
int chipCount = 0;

bool crewHas(const cloud::UploadMeta& m, int id) {
    for (int i = 0; i < m.crewCount; ++i)
        if (m.crewIds[i] == id) return true;
    return false;
}

void drawBulkBtn(Rect r, const char* text, bool primary, bool enabled) {
    uint16_t fill = !enabled ? c.bg : primary ? c.accent : c.btn;
    uint16_t fg = !enabled ? c.dim : primary ? c.bg : c.btnText;
    cv.fillRoundRect(r.x, r.y, r.w, r.h, 12, fill);
    cv.drawRoundRect(r.x, r.y, r.w, r.h, 12, enabled ? (primary ? c.accent : c.dim) : c.dim);
    cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextDatum(middle_center);
    cv.setTextColor(fg);
    cv.drawString(text, r.x + r.w / 2, r.y + r.h / 2);
}

void drawBulk() {
    cv.fillRect(0, HEADER_H, W, bodyH(), c.bg);
    chipCount = 0;

    bool busy = cloud::busy();
    int upNum = cloud::uploadingNumber();
    int pending = cloud::pendingUploads();
    int conflicts = cloud::uploadConflicts();
    if (!busy) bulkStopping = false;

    int y = HEADER_H + 18;
    cv.setFont(&fonts::FreeSansBold12pt7b);
    cv.setTextDatum(top_left);
    char line[96];
    if (upNum >= 0) {
        snprintf(line, sizeof(line), i18n::pick("Uploading S%04d... %d%%", "S%04d uploaden... %d%%"), upNum, cloud::progressPct());
        cv.setTextColor(c.accent);
    } else if (busy) {
        snprintf(line, sizeof(line), "%s", i18n::pick("Checking sessions, teams and boats...",
                                                      "Sessies, ploegen en boten controleren..."));
        cv.setTextColor(c.label);
    } else if (pending > 0) {
        snprintf(line, sizeof(line),
                 pending == 1 ? i18n::pick("%d session ready to upload", "%d sessie klaar om te uploaden")
                              : i18n::pick("%d sessions ready to upload", "%d sessies klaar om te uploaden"),
                 pending);
        cv.setTextColor(c.ok);
    } else if (conflicts > 0) {
        snprintf(line, sizeof(line),
                 conflicts == 1 ? i18n::pick("No new sessions ready (%d name conflict)",
                                             "Geen nieuwe sessies klaar (%d naamconflict)")
                                : i18n::pick("No new sessions ready (%d name conflicts)",
                                             "Geen nieuwe sessies klaar (%d naamconflicten)"),
                 conflicts);
        cv.setTextColor(c.warn);
    } else {
        snprintf(line, sizeof(line), "%s", i18n::pick("All sessions are up to date", "Alle sessies zijn up-to-date"));
        cv.setTextColor(c.label);
    }
    cv.drawString(line, 24, y);

    if (upNum >= 0) {
        int bx = 24, by = y + 34, bw = W - 48, bh = 12;
        cv.fillRoundRect(bx, by, bw, bh, 6, c.btn);
        int fillW = bw * std::max(0, std::min(100, cloud::progressPct())) / 100;
        if (fillW > 0) cv.fillRoundRect(bx, by, fillW, bh, 6, c.accent);
    }
    y += 58;

    cloud::UploadMeta meta = cloud::uploadMeta();
    const auto* picker = cloud::teamPicker(meta);

    auto drawChip = [&](int& cx, int& cy, int maxY, const char* text, bool selected, int kind, int id, int clubId) {
        cv.setFont(&fonts::FreeSans12pt7b);
        int tw = cv.textWidth(text);
        int cw = std::min(320, std::max(88, tw + 28));
        constexpr int CH = 42, GAP = 10;
        if (cx + cw > W - 24) {
            cx = 24;
            cy += CH + GAP;
        }
        if (cy + CH > maxY) return;
        cv.fillRoundRect(cx, cy, cw, CH, 10, selected ? c.accent : c.btn);
        cv.drawRoundRect(cx, cy, cw, CH, 10, selected ? c.accent : c.dim);
        cv.setTextDatum(middle_center);
        cv.setTextColor(selected ? c.bg : c.fg);
        cv.setClipRect(cx + 6, cy, cw - 12, CH);
        cv.drawString(text, cx + cw / 2, cy + CH / 2);
        cv.clearClipRect();
        if (chipCount < MAX_CHIPS) chips[chipCount++] = {{cx, cy, cw, CH}, kind, id, clubId};
        cx += cw + GAP;
    };

    const int bottomY = H - 78;

    // 1. Team selector
    cv.setFont(&fonts::FreeSansBold9pt7b);
    cv.setTextDatum(top_left);
    cv.setTextColor(c.label);
    cv.drawString(i18n::pick("TEAM", "PLOEG"), 24, y);
    y += 22;
    int cx = 24;
    if (!picker) {
        cv.setFont(&fonts::FreeSans12pt7b);
        cv.setTextColor(c.label);
        cv.drawString(cloud::hasContext()
                          ? i18n::pick("No teams on your account (uploads stay personal)",
                                       "Geen ploegen op je account (uploads blijven persoonlijk)")
                          : i18n::pick("Waiting for teams...", "Wachten op ploegen..."),
                      24, y + 6);
        y += 50;
    } else {
        drawChip(cx, y, bottomY - 120, i18n::pick("Personal", "Persoonlijk"), meta.teamId == 0, 0, 0, 0);
        for (int i = 0; i < picker->count; ++i) {
            const auto& t = picker->options[i];
            bool sel = (meta.teamId == t.id && meta.clubId == t.clubId);
            drawChip(cx, y, bottomY - 120, t.name, sel, 0, t.id, t.clubId);
        }
        y += 54;
    }

    // 2. Boat selector (for the selected team's club)
    if (picker && picker->hasSelection) {
        const auto& activeTeam = picker->selected;
        cv.setFont(&fonts::FreeSansBold9pt7b);
        cv.setTextDatum(top_left);
        cv.setTextColor(c.label);
        cv.drawString(i18n::pick("BOAT", "BOOT"), 24, y);
        y += 22;
        cx = 24;
        drawChip(cx, y, bottomY - 70, i18n::pick("None", "Geen"), meta.boatId == 0, 1, 0, activeTeam.clubId);
        for (int i = 0; i < activeTeam.boatCount; ++i) {
            char bname[60];
            if (activeTeam.boats[i].extra[0])
                snprintf(bname, sizeof(bname), "%s (%s)", activeTeam.boats[i].name, activeTeam.boats[i].extra);
            else
                strlcpy(bname, activeTeam.boats[i].name, sizeof(bname));
            drawChip(cx, y, bottomY - 70, bname, meta.boatId == activeTeam.boats[i].id, 1, activeTeam.boats[i].id,
                     activeTeam.clubId);
        }
        y += 54;

        // 3. Rowers selector (multi-select from selected team's members)
        cv.setFont(&fonts::FreeSansBold9pt7b);
        cv.setTextDatum(top_left);
        cv.setTextColor(c.label);
        cv.drawString(i18n::pick("ROWERS (TAP TO SELECT)", "ROEIERS (TIK OM TE KIEZEN)"), 24, y);
        y += 22;
        cx = 24;
        for (int i = 0; i < activeTeam.memberCount; ++i) {
            bool sel = crewHas(meta, activeTeam.members[i].id);
            drawChip(cx, y, bottomY - 10, activeTeam.members[i].name, sel, 2, activeTeam.members[i].id,
                     activeTeam.clubId);
        }
    }

    // Bottom action bar
    cv.drawFastHLine(0, bottomY - 10, W, c.dim);
    drawBulkBtn({24, bottomY, 160, 56}, i18n::pick("BACK", "TERUG"), false, true);
    drawBulkBtn({200, bottomY, 180, 56}, i18n::pick("REFRESH", "VERVERS"), false, !busy);
    if (upNum >= 0) {
        drawBulkBtn({W - 304, bottomY, 280, 56},
                    bulkStopping ? i18n::pick("STOPPING...", "STOPPEN...")
                                 : i18n::pick("STOP AFTER THIS", "STOP NA DEZE"),
                    false, !bulkStopping);
    } else {
        char upLbl[32];
        if (pending > 0) snprintf(upLbl, sizeof(upLbl), i18n::pick("UPLOAD ALL (%d)", "UPLOAD ALLES (%d)"), pending);
        else snprintf(upLbl, sizeof(upLbl), "%s", i18n::pick("UPLOAD ALL", "UPLOAD ALLES"));
        drawBulkBtn({W - 304, bottomY, 280, 56}, upLbl, true, !busy && pending > 0);
    }
}

void tapBulk(int x, int y) {
    const int bottomY = H - 78;
    Rect backR = {24, bottomY, 160, 56};
    Rect refreshR = {200, bottomY, 180, 56};
    Rect uploadR = {W - 304, bottomY, 280, 56};

    if (backR.hit(x, y)) {
        bulkOpen = false;
        dirty = true;
        return;
    }
    if (refreshR.hit(x, y)) {
        if (!cloud::busy()) {
            recordings::scan();
            cloud::checkSessions();
            dirty = true;
        }
        return;
    }
    if (uploadR.hit(x, y)) {
        if (cloud::uploadingNumber() >= 0) {
            if (!bulkStopping) {
                bulkStopping = true;
                cloud::stopAfterCurrent();
                dirty = true;
            }
        } else if (!cloud::busy() && cloud::pendingUploads() > 0) {
            bulkStopping = false;
            cloud::uploadPending();
            dirty = true;
        }
        return;
    }

    if (cloud::uploadingNumber() >= 0) return;  // lock selections while actively uploading
    for (int i = 0; i < chipCount; ++i) {
        if (!chips[i].r.hit(x, y)) continue;
        cloud::UploadMeta meta = cloud::uploadMeta();
        if (chips[i].kind == 0) {
            if (meta.teamId != chips[i].id || meta.clubId != chips[i].clubId) {
                meta = cloud::UploadMeta{};
                meta.teamId = chips[i].id;
                meta.clubId = chips[i].clubId;
                cloud::setUploadMeta(meta);
            }
        } else if (chips[i].kind == 1) {
            meta.boatId = chips[i].id;
            cloud::setUploadMeta(meta);
        } else if (chips[i].kind == 2) {
            int pos = -1;
            for (int k = 0; k < meta.crewCount; ++k)
                if (meta.crewIds[k] == chips[i].id) pos = k;
            if (pos >= 0) {
                for (int k = pos; k + 1 < meta.crewCount; ++k) meta.crewIds[k] = meta.crewIds[k + 1];
                meta.crewCount--;
            } else if (meta.crewCount < cloud::MAX_CREW_SELECT) {
                meta.crewIds[meta.crewCount++] = chips[i].id;
            }
            cloud::setUploadMeta(meta);
        }
        dirty = true;
        return;
    }
}

uint32_t signature() {
    uint32_t s = recordings::count() * 7907 ^ (uint32_t)editingName << 28 ^ (uint32_t)bulkOpen << 27 ^
                 (uint32_t)(reviewNumber + 1) * 92821u;
    s ^= (millis() < msgUntil) << 20 ^ (confirmIdx + 1) << 22;
    s ^= cloud::generation() * 2654435761u;
    return s;
}

}  // namespace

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
    recordings::scan();
    stravaOpen = false;
    refreshOnEntry = !cloud::sessionCheckInterrupted() && recordings::count() && cloud::isSignedIn() &&
                     (net::connected() || net::hasStoredNetwork());
    scroll = 0;
    confirmIdx = -1;
    editingName = false;
    bulkOpen = false;
    drag = Drag::None;
    dirty = true;
}

void leave() {
    stravaOpen = false;
    editingName = false;
    bulkOpen = false;
    if (reviewNumber >= 0) closeReview();
}

bool reviewing() { return reviewNumber >= 0 || bulkOpen || stravaOpen; }
bool editing() { return editingName; }

void back() {
    if (stravaOpen) stravaOpen = false;
    else if (editingName) editingName = false;
    else if (bulkOpen) bulkOpen = false;
    else if (reviewNumber >= 0) closeReview();
    dirty = true;
}

void draw(bool force) {
    // Keep the athlete stable while waiting for explicit confirmation. Poll
    // accepted jobs only while Sessions is visible, even with auto-upload off.
    if (!editingName && !bulkOpen && reviewNumber < 0 && !(stravaOpen && confirmGeneration) &&
        (refreshOnEntry || millis() - lastHistory >= 8000) && !cloud::busy()) {
        lastHistory = millis();
        if (refreshOnEntry || cloud::stravaHistoryPending()) refreshHistory();
    }
    uint32_t sig = signature();
    if (!force && !dirty && sig == lastSig) return;
    if (!force && millis() - lastDraw < FRAME_MS) return;
    lastDraw = millis();
    lastSig = sig;
    dirty = false;

    drawHeader();
    if (stravaOpen) drawStrava();
    else if (editingName) osk::draw(cv, HEADER_H, c);
    else if (bulkOpen) drawBulk();
    else if (reviewNumber >= 0) drawReview();
    else drawList();
    fb::push(cv, X0, Y0);
}

void tap(int x, int y) {
    x -= X0, y -= Y0;
    if (stravaOpen) tapStrava(x, y);
    else if (editingName) tapKeyboard(x, y);
    else if (bulkOpen) tapBulk(x, y);
    else if (reviewNumber >= 0) tapReview(x, y);
    else tapList(x, y);
}

void dragStart(int x, int y) {
    x -= X0, y -= Y0;
    dragX0 = x, dragY0 = y;
    if (editingName || bulkOpen || stravaOpen || y < HEADER_H) {
        drag = Drag::None;
    } else if (reviewNumber >= 0) {
        bool map = !revError && review::summary().hasGps && x < REV_MAP_W;
        drag = map ? Drag::Pan : Drag::None;
        dragLat0 = revLat;
        dragLon0 = revLon;
    } else {
        drag = Drag::Scroll;
        scrollStart = scroll;
    }
}

void dragMove(int x, int y) {
    x -= X0, y -= Y0;
    switch (drag) {
        case Drag::Scroll: scroll = std::max(0, std::min(maxScroll(), scrollStart - (y - dragY0))); break;
        case Drag::Pan:
            revLat = dragLat0 + (y - dragY0) * revMpp / 111320.0;
            revLon = dragLon0 - (x - dragX0) * revMpp / (111320.0 * cos(revLat * M_PI / 180.0));
            break;
        case Drag::None: return;
    }
    dirty = true;
}

void dragEnd(int x, int y) {
    dragMove(x, y);
    drag = Drag::None;
    dirty = true;
}

}  // namespace sessionsui
