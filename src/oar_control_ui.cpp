#include "oar_control_ui.h"

#include <cstring>

#include "logger.h"
#include "metrics.h"
#include "net.h"
#include "oar_cache.h"
#include "oar_control.h"
#include "oar_package.h"
#include "press_feedback.h"

namespace oarcontrolui {
namespace {
using oars::Side;
using oarctl::Action;

// Coordinates in the shared 1280 x 564 content sprite.
struct Button {
    int x, y, w, h = 64;
    bool hit(int px, int py) const { return px >= x && px < x+w && py >= y && py < y+h; }
    void draw(M5Canvas& c, const Palette& p, const char* label, bool enabled, bool lit = false) const {
        c.fillSmoothRoundRect(x, y, w, h, 12, enabled && lit ? p.accent : p.btn);
        c.setTextColor(!enabled ? p.dim : lit ? p.bg : p.btnText);
        c.setTextDatum(middle_center);
        c.setFont(&fonts::FreeSansBold12pt7b);
        c.drawString(label, x+w/2, y+h/2);
        if (enabled) press::outline(c, x, y, w, h, 12);
    }
};
constexpr Button SWITCH{996, 8, 260}, LINK{996, 152, 260}, REFRESH{720, 152, 260};
constexpr Button RATE[] = {{540, 242, 228}, {784, 242, 228}, {1028, 242, 228}};
constexpr Button START{720, 332, 260}, STOP{996, 332, 260}, POWER{996, 422, 260};
// Keep each confirmation clear of the button that opened it, even on a double tap.
constexpr Button ABORT{224, 348, 392, 68}, APPROVE{664, 348, 392, 68};
constexpr Button DOWNLOAD{996, 86, 260, 56}, REVIEW{948, 482, 308}, INSTALL{24, 482, 308};
Button rowButton(int i) { return {24 + (i%2)*624, 154 + (i/2)*79, 608, 72}; }

enum class Page { Controls, Link, Unlink, Power, Updates, Review };
Page page;
int seat = -1, shownCode = -1;
Side side;
uint16_t id;
bool drawn = false, approved = false, confirmable = false;
const char* notice = nullptr;
uint16_t selected[oars::MAX_SENSORS]{}, batch[oars::MAX_SENSORS]{};
char reviewedVersion[24]{};

void show(Page next) {
    page = next;
    drawn = approved = confirmable = false;
    shownCode = -1;
    notice = nullptr;
    press::touch.cancel();
}

const char* name(Side s) {
    return s == Side::Port ? "PORT" : s == Side::Starboard ? "STARBOARD" : "SINGLE";
}

struct Sensor {
    int seat;
    Side side;
    uint16_t id;
    bool online;
    int battery;
    oarctl::View status;

    bool ready() const { return online && status.capable && status.linked && !status.busy; }
    bool recording() const { return status.calibration && !strcmp(status.recorder, "REC"); }
    bool canPower() const { return ready() && status.known && !recording(); }
    const char* blocked(const oarcache::View& cache) const {
        if (!online) return "Offline";
        if (!status.capable) return "Telemetry only - upgrade via USB";
        if (!status.linked) return "Link in Management";
        if (!status.known) return "Refresh in Management";
        if (status.calibration) return "Calibration build - USB only";
        if (!status.ota) return "Incompatible firmware";
        if (!cache.ready) return "No verified update on SD";
        if (!oarpkg::newer(cache.cached, status.version)) return "No newer version on SD";
        if (battery < 0 || battery > 100) return "Battery unknown";
        if (battery < 25) return "Charge stick to at least 25%";
        return nullptr;
    }
};

// Never address a combined sculling seat. Check the physical ID and live eligibility
// again on every tap, including the final approval, not only when the button was drawn.
struct Snapshot {
    oarcache::View cache = oarcache::view();
    metrics::View tab = metrics::view();
    bool recording = tab.state == metrics::State::Running || logger::sessionOpen();
    bool installing = oarctl::installing();
    bool idle = !installing && !cache.busy && !oarctl::busy();
    Sensor rows[oars::MAX_SENSORS];
    int count = 0, current = -1;

    explicit Snapshot(const oars::View& sensors) {
        for (int i = 0; i < oars::MAX_SEATS; ++i) {
            const auto& s = sensors.seat[i];
            if (s.sculling) {
                add(i, Side::Port, s.port);
                add(i, Side::Starboard, s.starboard);
            } else add(i, Side::Single, s);
        }
    }
    void add(int i, Side which, const oars::SensorView& sensor) {
        if (!sensor.paired || !sensor.id || count >= oars::MAX_SENSORS) return;
        if (i == seat && which == side && sensor.id == id) current = count;
        auto v = oarctl::view(sensor.id);
        int battery = sensor.online && sensor.battery >= 0 ? sensor.battery : v.battery;
        rows[count++] = {i, which, sensor.id, sensor.online, battery, v};
    }
    const char* blocked() const {
        if (recording) return "Stop the Tab5 session first";
        if (!logger::sdReady()) return "No SD card";
        if (cache.busy) return "Downloading to SD...";
        if (!idle) return "Bluetooth busy";
        if (net::transferring() || net::scanning() || net::setupActive()) return "Wait for Wi-Fi activity to finish";
        if (!cache.ready) return "Download on Wi-Fi to install offline";
        if (tab.battery == -1) return "Checking Tab5 battery";
        if (tab.battery != -2 && tab.battery < 25) return "Charge Tab5 to at least 25%";
        return nullptr;
    }
    bool canDownload() const {
        return idle && !recording && logger::sdReady() && !net::transferring();
    }
    int queue(uint16_t* ids) const {
        int n = 0;
        for (int i = 0; i < oars::MAX_SENSORS; ++i) {
            if (!selected[i]) continue;
            if (i >= count || selected[i] != rows[i].id || rows[i].blocked(cache)) return -1;
            ids[n++] = selected[i];
        }
        return n;
    }
};

void text(M5Canvas& c, int x, int y, int width, uint16_t color, const char* s, bool bold = false) {
    c.setTextDatum(middle_left);
    c.setTextColor(color);
    if (bold) c.setFont(&fonts::FreeSansBold12pt7b);
    else c.setFont(&fonts::FreeSans12pt7b);
    if (c.textWidth(s) > width) c.setFont(&fonts::FreeSans9pt7b);
    c.setClipRect(x, y-17, width, 34);
    c.drawString(s, x, y);
    c.clearClipRect();
}

void drawControls(M5Canvas& c, const Palette& p, const Snapshot& f, const Sensor& s) {
    const auto& v = s.status;
    char buf[100];
    text(c, 24, 112, 190, s.online ? p.ok : p.warn, s.online ? "ONLINE" : "OFFLINE", true);
    snprintf(buf, sizeof(buf), "Battery   %d%%", s.battery);
    text(c, 236, 112, 240, p.fg, s.battery >= 0 ? buf : "Battery   --", true);
    snprintf(buf, sizeof(buf), "Firmware   %s", v.known ? v.version : "--");
    text(c, 490, 112, 488, p.fg, buf, true);
    text(c, 996, 112, 260, v.linked ? p.ok : p.label, v.linked ? "LINKED" : "NOT LINKED", true);
    for (int y = 139; y <= 499; y += 90) c.drawFastHLine(24, y, 1232, p.dim);
    const bool ready = f.idle && s.ready();
    const bool control = ready && v.known;
    const bool link = f.idle && !f.recording && (v.linked || (s.online && v.capable));
    text(c, 24, 166, 680, p.fg, "Control link", true);
    text(c, 24, 201, 680, p.label, !s.online ? "Wake the stick and bring it near the Tab5." :
         !v.capable ? "Telemetry only. Install control firmware once via USB." :
         v.linked ? "Refresh to read current settings from the stick." :
                    "Link once. Compare the code on both screens.");
    REFRESH.draw(c, p, "REFRESH", ready);
    LINK.draw(c, p, v.linked ? "UNLINK LOCALLY" : "LINK", link, !v.linked);
    snprintf(buf, sizeof(buf), "Broadcast rate   %u Hz", unsigned(v.hz));
    text(c, 24, 256, 492, p.fg, v.known && v.hz ? buf : "Broadcast rate   --", true);
    text(c, 24, 291, 492, p.label, "Saved on the stick. IMU stays at 100 Hz.");
    for (int i = 0; i < 3; ++i) {
        int hz = 20 + i*10;
        snprintf(buf, sizeof(buf), "%d Hz", hz);
        RATE[i].draw(c, p, buf, control, hz == v.hz);
    }
    if (v.known && v.calibration) {
        snprintf(buf, sizeof(buf), "Calibration recorder   %s", v.recorder);
        text(c, 24, 346, 680, p.fg, buf, true);
        text(c, 24, 381, 680, p.label, "Retrieve recordings and update this build via USB.");
        START.draw(c, p, "START", control && !strcmp(v.recorder, "READY"));
        STOP.draw(c, p, "STOP & SAVE", control && s.recording());
    } else {
        text(c, 24, 364, 940, p.label, "Start and Stop & save require the sticks3_cal firmware.");
    }
    text(c, 24, 454, 930, p.label, f.recording || s.recording() ? "Stop recording before powering off." :
         "Power off this stick only. Use its power button to turn it back on.");
    POWER.draw(c, p, "POWER OFF", f.idle && !f.recording && s.canPower());
    text(c, 24, 531, 1232, notice || v.failed ? p.warn : v.busy ? p.accent : p.fg,
         notice ? notice : v.message[0] ? v.message : "Select Firmware for offline updates.");
}

void drawPrompt(M5Canvas& c, const Palette& p, const Snapshot& f, const Sensor& s) {
    const bool link = page == Page::Link, power = page == Page::Power;
    c.setTextDatum(middle_center);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(p.fg);
    c.drawString(link ? "Check the code on the stick" : power ? "Power off this stick?" :
                 "Remove this control link from the Tab5?", 640, 152);
    shownCode = link && !approved ? oarctl::code(id) : -1;
    char buf[32];
    if (shownCode >= 0) snprintf(buf, sizeof(buf), "%06d", shownCode);
    else snprintf(buf, sizeof(buf), "Stick  %04X", id);
    c.setTextColor(p.accent);
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.drawString(buf, 640, 232);
    c.setFont(&fonts::FreeSans12pt7b);
    c.setTextColor(p.label);
    c.drawString(link ? (approved ? "Press A on the stick to finish linking." :
                 shownCode < 0 ? "Waiting for a code from the stick..." :
                 "If all six digits match, tap Codes match and press A on the stick. Otherwise abort.") :
                 power ? "Broadcasting will stop until the stick is turned back on." :
                 "The seat stays paired for telemetry. You will need to link again for control.", 640, 308);
    ABORT.draw(c, p, link ? "ABORT" : "CANCEL", true);
    confirmable = link ? shownCode >= 0 :
                  f.idle && !f.recording && (power ? s.canPower() : s.status.linked);
    APPROVE.draw(c, p, link ? "CODES MATCH" : power ? "CONFIRM POWER OFF" : "CONFIRM UNLINK", confirmable, true);
    if (link) text(c, 24, 513, 1232, p.label, s.status.message);
}

void drawRow(M5Canvas& c, const Palette& p, const Snapshot& f, int i) {
    const Sensor& s = f.rows[i];
    const auto& v = s.status;
    Button b = rowButton(i);
    bool queued = batch[i] == s.id;
    bool checked = (f.installing ? batch[i] : selected[i]) == s.id;
    const char* reason = s.blocked(f.cache);
    bool enabled = page == Page::Updates && f.idle && (checked || (!reason && !f.blocked()));
    c.fillSmoothRoundRect(b.x, b.y, b.w, b.h, 10, p.btn);
    c.drawRoundRect(b.x+14, b.y+22, 28, 28, 5, checked ? p.accent : enabled ? p.label : p.dim);
    if (checked) c.fillRoundRect(b.x+19, b.y+27, 18, 18, 3, p.accent);
    char buf[124], battery[12] = "--";
    if (s.battery >= 0) snprintf(battery, sizeof(battery), "%d%%", s.battery);
    snprintf(buf, sizeof(buf), "%d  %s   %04X", s.seat+1, name(s.side), s.id);
    text(c, b.x+56, b.y+20, 266, p.btnText, buf, true);
    snprintf(buf, sizeof(buf), "%s    %s", v.known ? v.version : "--", battery);
    text(c, b.x+330, b.y+20, 265, p.label, buf);
    const char* detail = reason ? reason : "Ready";
    uint16_t color = reason ? p.label : p.ok;
    if (queued && (f.installing || v.failed || v.message[0])) {
        snprintf(buf, sizeof(buf), "%s%d%%  %s%s", !f.installing && !s.online ? "Offline   " : "",
                 v.percent, v.failed ? "Failed: " : "",
                 v.message[0] ? v.message : v.busy ? "Installing" : "Queued");
        detail = buf;
        color = v.failed ? p.warn : f.installing ? p.accent : p.fg;
    } else if (v.failed && !reason) {
        detail = "Ready to retry";
        color = p.warn;
    }
    text(c, b.x+56, b.y+52, 540, color, detail);
    if (enabled) press::outline(c, b.x, b.y, b.w, b.h, 10);
}

void drawUpdates(M5Canvas& c, const Palette& p, const Snapshot& f) {
    const auto& cache = f.cache;
    char buf[128];
    snprintf(buf, sizeof(buf), "SD: %s     %s: %s", cache.ready ? cache.cached : "No verified package",
             cache.available ? "Available" : "Latest", cache.version[0] ? cache.version : "--");
    text(c, 24, 97, 950, p.fg, buf, true);
    text(c, 24, 131, 950, p.label, cache.message[0] ? cache.message :
         "Download on Wi-Fi once. Install on standard sticks offline.");
    snprintf(buf, sizeof(buf), "%d%%", cache.percent);
    DOWNLOAD.draw(c, p, cache.busy ? buf : "DOWNLOAD", page == Page::Updates && f.canDownload());
    for (int i = 0; i < f.count; ++i) drawRow(c, p, f, i);
    uint16_t ids[oars::MAX_SENSORS];
    int n = f.queue(ids);
    const char* reason = f.blocked();
    if (f.installing) {
        text(c, 24, 514, 900, p.accent, "Installing one at a time. Keep the Tab5 and sticks powered on.", true);
        REVIEW.draw(c, p, "CANCEL QUEUE", true);
    } else if (page == Page::Review) {
        confirmable = !reason && n > 0 && !strcmp(reviewedVersion, cache.cached);
        snprintf(buf, sizeof(buf), "Install %s on %d checked stick%s?", reviewedVersion, n, n == 1 ? "" : "s");
        text(c, 360, 514, 564, confirmable ? p.fg : p.warn,
             confirmable ? buf : reason ? reason : "Selection changed. Cancel and review again.", true);
        INSTALL.draw(c, p, "CONFIRM INSTALL", confirmable, true);
        REVIEW.draw(c, p, "CANCEL", true);
    } else {
        bool retry = false;
        for (int i = 0; i < f.count; ++i) if (selected[i] && f.rows[i].status.failed) retry = true;
        snprintf(buf, sizeof(buf), retry ? "REVIEW RETRY (%d)" : "REVIEW (%d)", n > 0 ? n : 0);
        REVIEW.draw(c, p, buf, !reason && n > 0, true);
        text(c, 24, 514, 900, notice || n < 0 ? p.warn : p.label,
             notice ? notice : reason ? reason : n < 0 ? "Uncheck unavailable sticks to continue." :
             "Select linked sticks to install or retry. Updates run one at a time.");
    }
}

void tapUpdates(int x, int y, const Snapshot& f) {
    if (f.installing) {
        if (REVIEW.hit(x,y)) oarctl::cancel();
        return;
    }
    if (page == Page::Review && REVIEW.hit(x,y)) return show(Page::Updates);
    if (!f.idle) return;
    if (page == Page::Updates) {
        if (DOWNLOAD.hit(x,y) && f.canDownload()) {
            memset(selected, 0, sizeof(selected));
            oarcache::download();
            return;
        }
        for (int i = 0; i < f.count; ++i) if (rowButton(i).hit(x,y)) {
            const Sensor& s = f.rows[i];
            if (selected[i]) selected[i] = 0;
            else if (!f.blocked() && !s.blocked(f.cache)) selected[i] = s.id;
            return;
        }
    }
    uint16_t ids[oars::MAX_SENSORS];
    int n = f.queue(ids);
    if (n <= 0 || f.blocked()) return;
    if (page == Page::Updates && REVIEW.hit(x,y)) {
        snprintf(reviewedVersion, sizeof(reviewedVersion), "%s", f.cache.cached);
        show(Page::Review);
    } else if (page == Page::Review && confirmable && INSTALL.hit(x,y) && !strcmp(reviewedVersion, f.cache.cached)) {
        show(Page::Updates);
        if (oarctl::update(ids, n)) {
            memcpy(batch, selected, sizeof(batch));
            memset(selected, 0, sizeof(selected));
        } else notice = "Cannot start update. Check battery, connection and SD card.";
    }
}

void send(Action action, uint8_t hz = 0) {
    show(Page::Controls);
    if (!oarctl::request(id, action, hz)) notice = "Request refused. Check the stick and try again.";
    else {
        // Subsequent requests reuse this stick's message and progress fields.
        for (auto& target : batch) if (target == id) target = 0;
        if (action == Action::Link) show(Page::Link);
    }
}
}  // namespace

bool visible() { return seat >= 0; }
bool locked() {
    return visible() && ((page != Page::Controls && page != Page::Updates) ||
                         oarctl::busy() || oarctl::installing() || oarcache::view().busy);
}
bool canBack() { return !locked() || page != Page::Updates; }
void open(int index, Side which, uint16_t sensor, bool linkNow) {
    seat = index;
    side = which;
    id = sensor;
    memset(selected, 0, sizeof(selected));
    show(Page::Controls);
    if (linkNow) send(Action::Link);
}
void close() {
    if (page == Page::Link) oarctl::cancel();
    seat = -1;
    show(Page::Controls);
}
void back() {
    if (!canBack()) return;
    if (page == Page::Link) oarctl::cancel();
    if (page == Page::Controls) {
        if (oarctl::busy()) oarctl::cancel();
        else close();
    } else show(page == Page::Review ? Page::Updates : Page::Controls);
}

void tap(int x, int y, const oars::View& sensors) {
    if (!drawn) return;
    Snapshot f(sensors);
    if (f.current < 0) return;
    const auto& s = f.rows[f.current];
    const auto& v = s.status;
    notice = nullptr;
    if (page == Page::Link || page == Page::Power || page == Page::Unlink) {
        if (ABORT.hit(x,y)) return back();
        if (!confirmable || !APPROVE.hit(x,y)) return;
        if (page == Page::Link) {
            if (!approved && shownCode >= 0 && shownCode == oarctl::code(id)) {
                approved = true;
                oarctl::confirm(id);
            }
        } else if (f.idle && !f.recording) {
            if (page == Page::Power && s.canPower()) send(Action::Shutdown);
            if (page == Page::Unlink && v.linked) send(Action::Unlink);
        }
        return;
    }
    if (SWITCH.hit(x,y) && f.idle && page != Page::Review)
        return show(page == Page::Updates ? Page::Controls : Page::Updates);
    if (page != Page::Controls) return tapUpdates(x, y, f);
    if (!f.idle) return;
    if (LINK.hit(x,y) && !f.recording) {
        if (v.linked) show(Page::Unlink);
        else if (s.online && v.capable) send(Action::Link);
        return;
    }
    if (!s.ready()) return;
    if (REFRESH.hit(x,y)) return send(Action::Status);
    if (!v.known) return;
    for (int i = 0; i < 3; ++i) if (RATE[i].hit(x,y)) return send(Action::Rate, 20 + i*10);
    if (POWER.hit(x,y) && !f.recording && s.canPower()) return show(Page::Power);
    if (!v.calibration) return;
    if (START.hit(x,y) && !strcmp(v.recorder, "READY")) send(Action::Start);
    if (STOP.hit(x,y) && s.recording()) send(Action::Stop);
}

void draw(M5Canvas& c, const Palette& p, const oars::View& sensors, bool compactTitle) {
    Snapshot f(sensors);
    c.fillSprite(p.bg);
    c.setTextSize(1);
    if (f.current < 0) {
        drawn = confirmable = false;
        text(c, 24, 110, 1232, p.warn, "Seat assignment changed. Go back and select the stick again.");
        if (page == Page::Link) back();
        return;
    }
    if (page == Page::Link && !oarctl::busy() && oarctl::code(id) < 0) show(Page::Controls);
    bool updates = page == Page::Updates || page == Page::Review;
    char title[72];
    if (compactTitle) snprintf(title, sizeof(title), "%s  /  Seat %d  /  %04X",
                               updates ? "Firmware" : "Controls", seat+1, id);
    else snprintf(title, sizeof(title), "%s   /   SEAT %d  %s   /   %04X",
                  updates ? "FIRMWARE" : "MANAGEMENT", seat+1, name(side), id);
    c.setTextDatum(middle_left);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(p.fg);
    c.drawString(title, 24, 40);
    c.drawFastHLine(0, 79, 1280, p.dim);
    if (page == Page::Controls || page == Page::Updates)
        SWITCH.draw(c, p, updates ? "CONTROLS" : "FIRMWARE", f.idle);
    if (updates) drawUpdates(c, p, f);
    else if (page == Page::Controls) drawControls(c, p, f, f.rows[f.current]);
    else drawPrompt(c, p, f, f.rows[f.current]);
    drawn = true;
}
}  // namespace oarcontrolui
