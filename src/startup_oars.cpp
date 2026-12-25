#include "startup_oars.h"

#include "hr.h"
#include "net.h"
#include "oar_control.h"
#include "oar_control_ui.h"
#include "oar_setup.h"
#include "ota.h"
#include "press_feedback.h"

namespace oarsetup {
namespace {
enum class Step { Boats, Arrange, Overview, Listen, Retry, Review, Details, Remove };
Step step;
OpenSeat openSeat;
AutoContinue timer;
uint32_t started, listeningSince;
uint16_t id;
Position target{};
oars::BoatPlan plan;
bool drawn, failed, scullTab;
int reused;
const char* notice;

struct Box {
    int x, y, w, h;
    int cx() const { return x + w / 2; }
    int cy() const { return y + h / 2; }
    bool hit(int px, int py) const { return px >= x && px < x+w && py >= y && py < y+h; }
};
constexpr Box LEFT{124, 464, 494, 84}, RIGHT{662, 464, 494, 84};
constexpr Box BACK{754, 8, 218, 64}, REMOVE{1000, 8, 236, 64};
constexpr Box ADVANCED{44, 8, 236, 64};
constexpr Box CONFIRM_REMOVE{432, 354, 416, 78};
constexpr Box SCULL{490, 10, 364, 64}, SWEEP{870, 10, 380, 64};
constexpr Box CHANGE_BOAT{26, 162, 322, 64}, FLIP{26, 380, 322, 64}, NEXT{26, 464, 322, 84};
constexpr Box SEAT_ORDER{26, 126, 322, 64}, ACTIVE_FIRST{26, 202, 322, 64};
constexpr Box tile(int n) { return {30 + (n%5)*246, 95 + (n/5)*116, 234, 104}; }
constexpr Box customCard(int n) { return {36 + (n%2)*610, 122 + (n/2)*85, 594, 76}; }
constexpr Box card(const oars::Boat& boat, Position pos) {
    int h = boat.seats == 5 ? 80 : boat.seats == 8 ? 82 : boat.seats == 4 ? 96 : 118;
    return {pos.blade == Side::Port ? 390 : 916, seatY(boat.seats, pos.seat)-h/2, 338, h};
}

void show(Step s) {
    step = s;
    drawn = failed = false;
    press::touch.cancel();
}

bool radioBusy() { return net::transferring() || ota::busy() || hr::pairing(); }
bool checking() { return radioBusy() || millis() - started < 3000; }

void listen() {
    notice = nullptr;
    id = 0;
    listeningSince = millis();
    oars::identify();
    show(Step::Listen);
}

void overview() {
    oars::cancelIdentify();
    notice = nullptr;
    show(Step::Overview);
}

void choose(int index, bool flip = false, const oars::BoatPlan* preview = nullptr) {
    reused = oars::selectBoat(index, flip, preview);
    if (reused < 0) { failed = true; return; }
    started = millis();
    overview();
}

const char* sideName(Side s) {
    return s == Side::Single ? "One oar" : s == Side::Port ? "Port" : "Starboard";
}

// Startup and Crew use the same 1280 x 564 content sprite.
struct Screen {
    M5Canvas& c;
    const Palette& p;

    void text(const char* s, int x, int y, uint16_t color, int size = 0, bool left = false) const {
        if (size == 3) c.setFont(&fonts::FreeSansBold24pt7b);
        else if (size == 2) c.setFont(&fonts::FreeSansBold18pt7b);
        else if (size == 1) c.setFont(&fonts::FreeSansBold12pt7b);
        else c.setFont(&fonts::FreeSans12pt7b);
        c.setTextDatum(left ? middle_left : middle_center);
        c.setTextColor(color);
        c.drawString(s, x, y);
    }
    void panel(Box b, uint16_t bg, bool enabled = true) const {
        c.fillSmoothRoundRect(b.x, b.y, b.w, b.h, 16, bg);
        if (enabled) press::outline(c, b.x, b.y, b.w, b.h, 16);
    }
    void button(Box b, const char* s, bool primary = false, bool danger = false) const {
        panel(b, primary ? p.accent : p.btn);
        text(s, b.cx(), b.cy(), danger ? p.warn : primary ? p.bg : p.btnText, b.h > 64 ? 2 : 1);
    }
    void heading(const char* title, const char* hint) const {
        text(title, 640, 43, p.fg, 3);
        text(hint, 640, 99, p.label);
    }
    void stick(bool highlight) const {
        // Front view: the highlighted button is below the display, not the side key.
        c.fillSmoothRoundRect(586, 144, 108, 206, 20, p.accent);
        c.fillSmoothRoundRect(597, 157, 86, 116, 9, p.bg);
        for (int i = 0; i < 4; ++i)
            c.fillRoundRect(613 + i*15, 239-i*14, 9, 10+i*14, 4, p.accent);
        c.fillCircle(640, 311, 23, highlight ? TFT_WHITE : p.bg);
        text("A", 640, 311, highlight ? press::INK : p.accent, 1);
        if (highlight) {
            c.drawWideLine(731, 311, 815, 311, 5, p.accent);
            c.drawWideLine(731, 311, 750, 294, 5, p.accent);
            c.drawWideLine(731, 311, 750, 328, 5, p.accent);
        }
    }
    void next(Box box, const char* label) const {
        char buf[48];
        if (timer.enabled) {
            snprintf(buf, sizeof(buf), "%s (%lu s)", label, (unsigned long)timer.secondsLeft(millis()));
            label = buf;
        }
        button(box, label, true);
    }
    void boats(const oars::View& v) const {
        text("Choose your boat", 30, 41, p.fg, 3, true);
        button(SCULL, "Sculling  /  2 oars each", scullTab);
        button(SWEEP, "Sweep  /  1 oar each", !scullTab);
        int n = 0;
        for (int i = 1; i < oars::BOAT_COUNT; ++i) {
            const auto& boat = oars::BOATS[i];
            if (boat.sculling != scullTab) continue;
            Box b = tile(n++);
            bool selected = i == v.boat;
            panel(b, selected ? p.accent : p.btn);
            text(boat.code, b.cx(), b.y+33, selected ? p.bg : p.btnText, 2);
            text(boat.name, b.cx(), b.y+76, selected ? p.bg : p.label);
        }
        if (v.hasCustom) button(tile(n), "Custom");
        if (failed) text("Could not save the boat.", LEFT.cx(), LEFT.cy(), p.warn);
        else text(v.hasKnownSensors ? "Choose a boat to review its sensors." : "You can add sensors after choosing a boat.",
                  LEFT.cx(), LEFT.cy(), p.label);
        if (v.boat || v.hasCustom) button(RIGHT, "Back");
        else next(RIGHT, "Skip for now");
    }
    void number(int x, int y, int seat, int r = 30) const {
        c.fillCircle(x, y, r, oars::SEAT_COLOR[seat]);
        if (openSeat && step == Step::Overview && press::touch.hit(x-r, y-r, 2*r, 2*r))
            c.drawCircle(x, y, r-2, TFT_WHITE);
        char n[] = {char('1'+seat), 0};
        text(n, x, y, TFT_BLACK, 2);
    }
    void sideHeader(int x, Side side) const {
        c.fillSmoothRoundRect(x-102, 4, 204, 38, 12, sideColor(side, p.accent));
        text(sideName(side), x, 23, TFT_WHITE, 1);
    }
    void activity(int x, int y, bool active, bool waiting, uint16_t fg, uint16_t bg) const {
        if (active) {
            c.fillCircle(x, y, 13, fg);
            c.drawWideLine(x-7, y, x-2, y+5, 3, bg);
            c.drawWideLine(x-2, y+5, x+7, y-5, 3, bg);
        } else {
            c.drawCircle(x, y, 12, fg);
            c.drawCircle(x, y, 11, fg);
            if (waiting) {
                for (int dx : {-6, 0, 6}) c.fillCircle(x+dx, y, 2, fg);
            } else c.drawWideLine(x-6, y, x+6, y, 3, fg);
        }
        text(active ? "Active" : waiting ? "Checking..." : "Inactive", x+23, y, fg, 0, true);
    }
    void sensor(Box b, const oars::SensorView& s, bool full) const {
        bool preview = step == Step::Arrange;
        if (!s.paired) {
            panel(b, p.btn, !full && !preview);
            text(full ? "Limit reached" : preview ? "Empty" : "+  Add sensor",
                 b.cx(), b.cy(), full || preview ? p.label : p.accent, 1);
            return;
        }
        // A heavy outline marks a live signal. Keep side colours independent
        // and draw press feedback last so a touch remains visible on either.
        int border = s.online ? 5 : 1;
        uint16_t bg = s.online ? p.bg : p.btn;
        uint16_t fg = s.online ? p.fg : p.label;
        panel(b, s.online ? p.accent : p.dim, false);
        c.fillSmoothRoundRect(b.x+border, b.y+border, b.w-2*border, b.h-2*border, 16-border, bg);
        if (!preview) press::outline(c, b.x, b.y, b.w, b.h, 16);
        char buf[32];
        int x = b.x + b.w - 338;
        c.fillSmoothRoundRect(x+14, b.cy()-28, 72, 56, 12, sideColor(lidSide(s), press::INK));
        text(s.lid, x+50, b.cy(), TFT_WHITE, 2);
        text(s.idText, x+105, b.cy()-17, fg, 1, true);
        activity(x+118, b.cy()+16, s.online, checking(), s.online ? p.accent : fg, bg);
        if (preview) return;
        if (s.online && s.battery >= 0) {
            snprintf(buf, sizeof(buf), "%d%%", s.battery);
            text(buf, x+246, b.cy()-17, s.battery <= 25 ? p.warn : fg, 1);
        }
        c.drawWideLine(x+304, b.cy()-8, x+312, b.cy(), 3, fg);
        c.drawWideLine(x+304, b.cy()+8, x+312, b.cy(), 3, fg);
    }
    void distribution(const oars::Boat& boat) const {
        char buf[48];
        text("Sensor order", 26, 36, p.fg, 3, true);
        snprintf(buf, sizeof(buf), "%s   /   %s", boat.code, boat.name);
        text(buf, 28, 88, p.fg, 1, true);
        bool bySeat = plan.mode == oars::Distribution::SeatOrder;
        button(SEAT_ORDER, "Keep seat order", bySeat);
        button(ACTIVE_FIRST, "Active first", !bySeat);
        text(failed ? "Could not save the boat." : bySeat ? "Match the lid labels," : "Use awake sensors first.",
             28, 304, failed ? p.warn : p.label, 0, true);
        text(failed ? "Try again." : bySeat ? "even if asleep." : "Check their lid labels.",
             28, 338, p.label, 0, true);
        button(FLIP, "Back");
        button(NEXT, "Use boat", true);
    }
    void dashboard(const oars::View& v, const List& list) const {
        if (v.custom) {
            // A manual configuration can mix rigs. Keep every stick accessible.
            heading("Custom seats", "These assignments use a custom layout. Tap a sensor to manage it.");
            for (int i = 0; i < list.count; ++i) {
                const auto& e = list.rows[i];
                Box b = customCard(i);
                sensor(b, *e.sensor, false);
                number(b.x+48, b.cy(), e.seat);
                text(sideName(e.side), b.x+162, b.cy(), p.btnText, 1);
            }
            button(LEFT, "Change boat");
            next(RIGHT, openSeat ? "Advanced seats" : "Continue");
            return;
        }
        const auto& boat = oars::BOATS[v.boat];
        bool full = list.count == oars::MAX_SENSORS;
        if (step == Step::Arrange) distribution(boat);
        else summary(boat, list, full);
        sideHeader(559, Side::Port);
        text("Bow", HULL, 20, p.label, 1);
        sideHeader(1085, Side::Starboard);
        const auto hull = setupHull(boat.seats);
        const auto& shell = p.bg == TFT_BLACK ? rowing::SHELL_NIGHT : rowing::SHELL_DAY;
        hull.draw(c, shell);
        for (int i = 0; i < boat.positions(); ++i) {
            Position pos = position(boat, v.mirrored, i);
            Box b = card(boat, pos);
            int dir = pos.blade == Side::Port ? -1 : 1;
            int lock = HULL + dir*70;
            uint16_t color = sideColor(pos.blade, shell.shaft);
            hull.rigger(c, lock, b.cy(), boat.seats == 8 ? 14 : 20, shell.rail);
            c.drawWideLine(lock, b.cy(), dir < 0 ? b.x+b.w : b.x, b.cy(), 2, color);
            c.fillCircle(lock, b.cy(), 6, color);
            sensor(b, pos.sensor(v), full);
        }
        for (int i = 0; i < boat.seats; ++i) {
            int y = seatY(boat.seats, i);
            if (i) hull.divider(c, (seatY(boat.seats, i-1)+y)/2, shell.rail);
            const char n[] = {char('1'+i), 0};
            text(n, HULL, y, shell.number, 2);
            if (openSeat && step == Step::Overview) {
                int half = seatHitHalf(boat.seats);
                press::outline(c, HULL-74, y-half, 148, 2*half, 12);
            }
        }
        if (boat.cox) {
            c.fillCircle(HULL, COX_Y, 9, shell.rail);
            c.fillCircle(HULL, COX_Y, 6, shell.deck);
            text("Cox", HULL+60, COX_Y, p.label, 1);
        }
    }
    void summary(const oars::Boat& boat, const List& list, bool full) const {
        char buf[64];
        text("Oar sensors", 26, 32, p.fg, 3, true);
        snprintf(buf, sizeof(buf), "%s   /   %s", boat.code, boat.name);
        text(buf, 28, 90, p.fg, 1, true);
        snprintf(buf, sizeof(buf), "%s  /  %d %s", boat.sculling ? "Sculling" : "Sweep",
                 boat.seats, boat.seats == 1 ? "rower" : "rowers");
        text(buf, 28, 128, p.label, 0, true);
        button(CHANGE_BOAT, "Change boat");
        snprintf(buf, sizeof(buf), "%d of %d active", list.active, list.count);
        text(list.count ? buf : "No sensors yet", 28, 270, p.fg, 2, true);
        const bool five = boat.positions() > oars::MAX_SENSORS;
        bool justReused = reused > 0 && millis() - started < 8000;
        if (justReused) snprintf(buf, sizeof(buf), "Reused %d sensor%s.", reused, reused == 1 ? "" : "s");
        text(failed ? "Could not switch sides." : justReused ? buf : five ? "Up to 8 sensors per boat." :
             checking() && list.count ? "Checking for sensors..." :
             list.active < list.count ? "Wake inactive sensors." : "Seat 1 is at the bow.",
             28, 319, failed ? p.warn : p.label, 0, true);
        text(justReused ? "Check the lid labels." : openSeat ? "Tap a seat for setup." :
             list.count < boat.positions() && !full ? "Tap + to add a sensor." : "Tap a sensor to manage it.",
             28, 352, p.label, 0, true);
        if (!boat.sculling) button(FLIP, "Swap sweep sides");
        if (openSeat) button(NEXT, "Advanced seats", true);
        else next(NEXT, "Continue");
    }
    void review() const {
        char buf[96];
        heading("Check your sensor", "Compare the four characters with the ID on the stick before saving.");
        snprintf(buf, sizeof(buf), "Sensor %04X", id);
        text(buf, 640, 205, p.accent, 3);
        number(461, 297, target.seat);
        snprintf(buf, sizeof(buf), "Seat %d   /   %s", target.seat+1, sideName(target.blade));
        text(buf, 516, 297, p.fg, 2, true);
        if (failed) text("Could not save this sensor. Cancel and check the seat.", 640, 412, p.warn);
        button(LEFT, "Cancel");
        button(RIGHT, "Save sensor", true);
    }
    void details(const Entry& e, const oars::View& v) const {
        const auto& s = *e.sensor;
        auto control = oarctl::view(s.id);
        char buf[100];
        snprintf(buf, sizeof(buf), "%s   /   Sensor %04X", s.lid, s.id);
        text(buf, 640, 42, p.fg, 3);
        Side blade = e.side == Side::Single && !v.custom ? oars::BOATS[v.boat].blade(e.seat, v.mirrored) : e.side;
        number(438, 103, e.seat, 26);
        snprintf(buf, sizeof(buf), "Seat %d   /   %s", e.seat+1, sideName(blade));
        text(buf, 640, 103, p.label);
        button(LEFT, step == Step::Remove ? "Keep sensor" : "All sensors");
        if (step == Step::Remove) {
            text("Remove this sensor from its seat?", 640, 213, p.fg, 2);
            text("The stick keeps its control link and recordings. You can add it again later.", 640, 281, p.label);
            if (failed) text("Could not remove this sensor. Try again.", 640, 323, p.warn);
            button(CONFIRM_REMOVE, "Remove sensor", false, true);
            return;
        }
        button(REMOVE, "Remove");
        if (openSeat) button(ADVANCED, "Seat setup");
        if (notice) text(notice, 640, 152, p.accent, 1);
        bool battery = s.online && s.battery >= 0;
        activity(battery ? 474 : 579, 212, s.online, checking(), p.fg, p.bg);
        if (battery) {
            snprintf(buf, sizeof(buf), "Battery %d%%", s.battery);
            text(buf, 740, 212, s.battery <= 25 ? p.warn : p.fg, 1);
        }
        text(!s.online ? "Turn the stick on and bring it close. If charging, move it to wake it." :
             !control.capable ? "Ready to row. Update the stick by USB to enable controls." :
             control.linked ? "Ready to row. This Tab5 can also control the stick." :
             "Ready to row. Link controls only if you want to change settings from the Tab5.", 640, 282, p.label);
        text(!s.online ? "It will reconnect automatically. No need to add it again." :
             control.capable && !control.linked ? "Compare the codes on both screens before approving." :
             control.linked ? "Use Refresh in Manage to read the current settings." : "", 640, 335, p.label);
        if (radioBusy()) text("Waiting for startup checks to finish...", RIGHT.cx(), RIGHT.cy(), p.label);
        else if (s.online && control.capable) button(RIGHT, control.linked ? "Manage" : "Link controls", true);
    }
};
}  // namespace

void begin(bool automatic, OpenSeat editor) {
    openSeat = editor;
    started = millis();
    reused = 0;
    oars::watchSavedSensors(true);
    timer = {automatic, started};
    const auto v = oars::view();
    scullTab = !v.boat || oars::BOATS[v.boat].sculling;
    if (!v.boat && !v.hasCustom) show(Step::Boats);
    else overview();
}

bool back() {
    switch (step) {
        case Step::Overview: return false;
        case Step::Boats: {
            const auto v = oars::view();
            if (!v.boat && !v.hasCustom) return false;
            break;
        }
        case Step::Arrange: show(Step::Boats); return true;
        case Step::Remove: show(Step::Details); return true;
        default: break;
    }
    overview();
    return true;
}

bool leave() {
    if (oarcontrolui::locked()) return false;
    if (oarcontrolui::visible()) oarcontrolui::close();
    oars::cancelIdentify();
    oars::watchSavedSensors(false);
    openSeat = nullptr;
    return true;
}

bool update(bool pressed) {
    if (pressed) timer.enabled = false;
    if (step == Step::Listen && !pressed) {
        if (radioBusy()) listeningSince = millis();
        else if ((id = oars::identified())) {
            const auto v = oars::view();
            if (List(v).find(id)) {
                oars::cancelIdentify();
                notice = "Already saved on this Tab5";
                show(Step::Details);
            } else show(Step::Review);
        } else if (millis() - listeningSince >= 20000) {
            oars::cancelIdentify();
            show(Step::Retry);
        }
    }
    return timer.enabled && !timer.secondsLeft(millis());
}

void draw(M5Canvas& canvas, const Palette& colors) {
    Screen ui{canvas, colors};
    canvas.setTextSize(1);
    const auto v = oars::view(step == Step::Arrange ? &plan : nullptr);
    const List list(v);
    drawn = true;
    if (oarcontrolui::visible()) {
        oarcontrolui::draw(canvas, colors, v, true);
        if (oarcontrolui::canBack()) ui.button(BACK, "Back");
        return;
    }
    switch (step) {
        case Step::Boats: ui.boats(v); break;
        case Step::Arrange:
        case Step::Overview: ui.dashboard(v, list); break;
        case Step::Listen:
        case Step::Retry: {
            bool retry = step == Step::Retry;
            bool ready = !radioBusy() && hr::diagnostics().scanning;
            ui.heading(retry ? "No sensor found" : ready ? "Press the front button" : "Getting Bluetooth ready",
                       retry ? "Check the stick is charged and switched on, then bring it closer." :
                       ready ? "Briefly press A on just one stick. Release it without holding." :
                       "Turn on your stick and hold it near the Tab5. Wait for the button prompt.");
            ui.stick(ready && !retry);
            char buf[96];
            snprintf(buf, sizeof(buf), "Seat %d  /  %s     -     If asleep, press once to wake it first.",
                     target.seat+1, sideName(target.blade));
            ui.text(buf, 640, 403, colors.label);
            ui.button(LEFT, "Cancel");
            if (retry) ui.button(RIGHT, "Try again", true);
            break;
        }
        case Step::Review: ui.review(); break;
        case Step::Details:
        case Step::Remove:
            if (auto e = list.find(id)) ui.details(*e, v);
            else { overview(); ui.dashboard(v, list); }
            break;
    }
}

bool tap(int x, int y) {
    timer.enabled = false;
    if (!drawn) return false;
    const auto v = oars::view();
    const List list(v);
    if (oarcontrolui::visible()) {
        if (BACK.hit(x,y)) {
            if (oarcontrolui::canBack()) oarcontrolui::back();
            if (!oarcontrolui::visible()) overview();
        } else oarcontrolui::tap(x, y, v);
        return false;
    }
    bool left = LEFT.hit(x,y), right = RIGHT.hit(x,y);
    switch (step) {
        case Step::Boats: {
            if (right) {
                if (!v.boat && !v.hasCustom) return true;
                overview();
            } else if (SCULL.hit(x,y) || SWEEP.hit(x,y)) {
                scullTab = SCULL.hit(x,y);
                show(Step::Boats);
            } else {
                int n = 0;
                for (int i = 1; i < oars::BOAT_COUNT; ++i) {
                    if (oars::BOATS[i].sculling != scullTab) continue;
                    if (!tile(n++).hit(x,y)) continue;
                    if (v.hasKnownSensors && oars::planBoat(i, oars::Distribution::SeatOrder, plan) && plan.reused)
                        show(Step::Arrange);
                    else choose(i);
                    return false;
                }
                if (v.hasCustom && tile(n).hit(x,y)) choose(0);
            }
            break;
        }
        case Step::Arrange:
            if (FLIP.hit(x,y)) show(Step::Boats);
            else if (NEXT.hit(x,y)) choose(plan.fleet.selected, false, &plan);
            else if (SEAT_ORDER.hit(x,y) || ACTIVE_FIRST.hit(x,y)) {
                auto mode = SEAT_ORDER.hit(x,y) ? oars::Distribution::SeatOrder : oars::Distribution::ActiveFirst;
                failed = !oars::planBoat(plan.fleet.selected, mode, plan);
            }
            break;
        case Step::Overview: {
            const auto& boat = oars::BOATS[v.boat];
            reused = 0;
            if (v.custom ? right : NEXT.hit(x,y)) {
                if (!openSeat) return true;
                openSeat(-1);
                return false;
            }
            if (v.custom ? left : CHANGE_BOAT.hit(x,y)) {
                scullTab = !v.boat || boat.sculling;
                show(Step::Boats);
            } else if (v.custom) {
                for (int i = 0; i < list.count; ++i) if (customCard(i).hit(x,y)) {
                    if (openSeat && x < customCard(i).x+100) {
                        openSeat(list.rows[i].seat);
                        break;
                    }
                    id = list.rows[i].sensor->id;
                    show(Step::Details);
                }
            } else if (int seat = seatAt(boat.seats, x, y); openSeat && seat >= 0) {
                openSeat(seat);
            } else if (!boat.sculling && FLIP.hit(x,y)) choose(v.boat, true);
            else for (int i = 0; i < boat.positions(); ++i) {
                Position pos = position(boat, v.mirrored, i);
                if (!card(boat, pos).hit(x,y)) continue;
                const auto& s = pos.sensor(v);
                if (s.paired) {
                    id = s.id;
                    show(Step::Details);
                } else if (list.count < oars::MAX_SENSORS) {
                    target = pos;
                    listen();
                }
                break;
            }
            break;
        }
        case Step::Listen:
        case Step::Retry:
            if (left) overview();
            else if (right && step == Step::Retry) listen();
            break;
        case Step::Review:
            if (left) overview();
            else if (right) {
                if (!oars::saveIdentified(target.seat, target.side, id)) failed = true;
                else {
                    notice = "Sensor saved";
                    started = millis();
                    show(Step::Details);
                }
            }
            break;
        case Step::Details:
        case Step::Remove: {
            auto e = list.find(id);
            if (!e) { overview(); break; }
            if (step == Step::Remove) {
                if (left) show(Step::Details);
                else if (CONFIRM_REMOVE.hit(x,y)) {
                    if (!oars::forget(e->seat, e->side)) failed = true;
                    else if (!v.boat && list.count == 1) show(Step::Boats);
                    else overview();
                }
            } else if (left) overview();
            else if (openSeat && ADVANCED.hit(x,y)) {
                overview();
                openSeat(e->seat);
            } else if (REMOVE.hit(x,y)) show(Step::Remove);
            else if (right && e->sensor->online && !radioBusy()) {
                auto ctl = oarctl::view(id);
                if (ctl.capable) oarcontrolui::open(e->seat, e->side, id, !ctl.linked);
            }
            break;
        }
    }
    return false;
}
}  // namespace oarsetup
