#include "oar_control_ui.h"

#include <cstring>

#include "i18n.h"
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
constexpr Button REFRESH_ALL{720, 86, 260, 56};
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
// Sweep and port share the first slot. Starboard has its own read per visit.
uint16_t checkedSticks[2]{};
uint16_t& checkedStick(Side blade) { return checkedSticks[blade == Side::Starboard]; }
uint32_t retryAt = 0;
char reviewedVersion[24]{};

void show(Page next) {
    page = next;
    drawn = approved = confirmable = false;
    shownCode = -1;
    notice = nullptr;
    press::touch.cancel();
}

const char* name(Side s) {
    return s == Side::Port ? i18n::pick("PORT", "BAKBOORD")
         : s == Side::Starboard ? i18n::pick("STARBOARD", "STUURBOORD")
                                : i18n::pick("SINGLE", "RIEM");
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
        if (!status.capable) return i18n::pick("Telemetry only - upgrade via USB", "Alleen telemetrie - update via USB");
        if (!status.linked) return i18n::pick("Link in Management", "Koppel in Beheer");
        if (!status.known) return status.failed ? status.message : i18n::pick("Tap Refresh all", "Tik op Alles verversen");
        if (status.calibration) return i18n::pick("Calibration build - USB only", "Kalibratie-versie - alleen USB");
        if (!status.ota) return i18n::pick("Incompatible firmware", "Niet-compatibele firmware");
        if (!cache.ready) return i18n::pick("No verified update on SD", "Geen geverifieerde update op SD");
        if (!oarpkg::newer(cache.cached, status.version)) return i18n::pick("No newer version on SD", "Geen nieuwere versie op SD");
        if (battery < 0 || battery > 100) return i18n::pick("Battery unknown", "Accu onbekend");
        if (battery < 25) return i18n::pick("Charge stick to at least 25%", "Laad stick op tot minstens 25%");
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
    bool refreshing = !installing && oarctl::busy() && page == Page::Updates;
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
        if (recording) return i18n::pick("Stop the Tab5 session first", "Stop eerst de Tab5-sessie");
        if (!logger::sdReady()) return i18n::pick("No SD card", "Geen SD-kaart");
        if (cache.busy) return i18n::pick("Downloading to SD...", "Downloaden naar SD...");
        if (!idle) return i18n::pick("Bluetooth busy", "Bluetooth bezig");
        if (net::transferring() || net::scanning() || net::setupActive())
            return i18n::pick("Wait for Wi-Fi activity to finish", "Wacht tot Wi-Fi klaar is");
        if (!cache.ready) return i18n::pick("Download on Wi-Fi to install offline", "Download via Wi-Fi om offline te installeren");
        if (tab.battery == -1) return i18n::pick("Checking Tab5 battery", "Tab5-accu controleren");
        if (tab.battery != -2 && tab.battery < 25) return i18n::pick("Charge Tab5 to at least 25%", "Laad Tab5 op tot minstens 25%");
        return nullptr;
    }
    int refreshTargets(uint16_t* ids) const {
        if (!idle || recording || net::transferring() || net::scanning() || net::setupActive()) return 0;
        int n = 0;
        for (int i = 0; i < count; ++i)
            if (rows[i].ready()) ids[n++] = rows[i].id;
        return n;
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
    snprintf(buf, sizeof(buf), i18n::pick("Battery   %d%%", "Accu   %d%%"), s.battery);
    text(c, 236, 112, 240, p.fg, s.battery >= 0 ? buf : i18n::pick("Battery   --", "Accu   --"), true);
    snprintf(buf, sizeof(buf), "Firmware   %s", v.known ? v.version : "--");
    text(c, 490, 112, 488, p.fg, buf, true);
    text(c, 996, 112, 260, v.linked ? p.ok : p.label,
         v.linked ? i18n::pick("LINKED", "GEKOPPELD") : i18n::pick("NOT LINKED", "NIET GEKOPPELD"), true);
    for (int y = 139; y <= 499; y += 90) c.drawFastHLine(24, y, 1232, p.dim);
    const bool ready = f.idle && s.ready();
    const bool control = ready && v.known;
    const bool link = f.idle && !f.recording && (v.linked || (s.online && v.capable));
    text(c, 24, 166, 680, p.fg, i18n::pick("Control link", "Beheerkoppeling"), true);
    text(c, 24, 201, 680, p.label,
         !s.online ? i18n::pick("Wake the stick and bring it near the Tab5.", "Wek de stick en houd hem bij de Tab5.")
         : !v.capable ? i18n::pick("Telemetry only. Install control firmware once via USB.",
                                   "Alleen telemetrie. Installeer eenmalig beheerfirmware via USB.")
         : v.linked ? i18n::pick("Settings are read automatically when connected.",
                                 "Instellingen worden automatisch opgehaald bij verbinding.")
                    : i18n::pick("Link once. Compare the code on both screens.",
                                 "Koppel eenmalig. Vergelijk de code op beide schermen."));
    REFRESH.draw(c, p, i18n::pick("REFRESH", "VERVERS"), ready);
    LINK.draw(c, p, v.linked ? i18n::pick("UNLINK LOCALLY", "ONTKOPPEL LOKAAL") : i18n::pick("LINK", "KOPPEL"), link, !v.linked);
    snprintf(buf, sizeof(buf), i18n::pick("Broadcast rate   %u Hz", "Zendsnelheid   %u Hz"), unsigned(v.hz));
    text(c, 24, 256, 492, p.fg, v.known && v.hz ? buf : i18n::pick("Broadcast rate   --", "Zendsnelheid   --"), true);
    text(c, 24, 291, 492, p.label, i18n::pick("Saved on the stick. IMU stays at 100 Hz.",
                                              "Opgeslagen op de stick. IMU blijft op 100 Hz."));
    for (int i = 0; i < 3; ++i) {
        int hz = 20 + i*10;
        snprintf(buf, sizeof(buf), "%d Hz", hz);
        RATE[i].draw(c, p, buf, control, hz == v.hz);
    }
    if (v.known && v.calibration) {
        snprintf(buf, sizeof(buf), i18n::pick("Calibration recorder   %s", "Kalibratie-opname   %s"), v.recorder);
        text(c, 24, 346, 680, p.fg, buf, true);
        text(c, 24, 381, 680, p.label, i18n::pick("Retrieve recordings and update this build via USB.",
                                                  "Haal opnames op en update deze versie via USB."));
        START.draw(c, p, "START", control && !strcmp(v.recorder, "READY"));
        STOP.draw(c, p, i18n::pick("STOP & SAVE", "STOP & OPSLAAN"), control && s.recording());
    } else {
        text(c, 24, 364, 940, p.label, i18n::pick("Start and Stop & save require the sticks3_cal firmware.",
                                                  "Start en Stop & opslaan vereisen de sticks3_cal-firmware."));
    }
    text(c, 24, 454, 930, p.label,
         f.recording || s.recording()
             ? i18n::pick("Stop recording before powering off.", "Stop eerst de opname voor het uitschakelen.")
             : i18n::pick("Power off this stick only. Use its power button to turn it back on.",
                          "Schakel alleen deze stick uit. Gebruik de aan/uit-knop om hem weer aan te zetten."));
    POWER.draw(c, p, i18n::pick("POWER OFF", "UITSCHAKELEN"), f.idle && !f.recording && s.canPower());
    text(c, 24, 531, 1232, notice || v.failed ? p.warn : v.busy ? p.accent : p.fg,
         notice ? notice : v.message[0] ? v.message : i18n::pick("Select Firmware for offline updates.",
                                                                  "Kies Firmware voor offline updates."));
}

void drawPrompt(M5Canvas& c, const Palette& p, const Snapshot& f, const Sensor& s) {
    const bool link = page == Page::Link, power = page == Page::Power;
    c.setTextDatum(middle_center);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(p.fg);
    c.drawString(link ? i18n::pick("Check the code on the stick", "Controleer de code op de stick")
                 : power ? i18n::pick("Power off this stick?", "Deze stick uitschakelen?")
                         : i18n::pick("Remove this control link from the Tab5?",
                                      "Beheerkoppeling van de Tab5 verwijderen?"),
                 640, 152);
    shownCode = link && !approved ? oarctl::code(id) : -1;
    char buf[32];
    if (shownCode >= 0) snprintf(buf, sizeof(buf), "%06d", shownCode);
    else snprintf(buf, sizeof(buf), "Stick  %04X", id);
    c.setTextColor(p.accent);
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.drawString(buf, 640, 232);
    c.setFont(&fonts::FreeSans12pt7b);
    c.setTextColor(p.label);
    c.drawString(link ? (approved ? i18n::pick("Press A on the stick to finish linking.",
                                               "Druk op A op de stick om het koppelen af te ronden.")
                         : shownCode < 0 ? i18n::pick("Waiting for a code from the stick...",
                                                      "Wachten op code van de stick...")
                                         : i18n::pick("If all six digits match, tap Codes match and press A on the stick. Otherwise abort.",
                                                      "Alle zes cijfers gelijk? Tik op Codes gelijk en druk op A op de stick. Breek anders af."))
                 : power ? i18n::pick("Broadcasting will stop until the stick is turned back on.",
                                      "Het zenden stopt tot de stick weer wordt aangezet.")
                         : i18n::pick("The seat stays paired for telemetry. You will need to link again for control.",
                                      "De plek blijft gekoppeld voor telemetrie. Voor beheer moet je opnieuw koppelen."),
                 640, 308);
    ABORT.draw(c, p, link ? i18n::pick("ABORT", "AFBREKEN") : i18n::pick("CANCEL", "ANNULEER"), true);
    confirmable = link ? shownCode >= 0 :
                  f.idle && !f.recording && (power ? s.canPower() : s.status.linked);
    APPROVE.draw(c, p,
                 link ? i18n::pick("CODES MATCH", "CODES GELIJK")
                 : power ? i18n::pick("CONFIRM POWER OFF", "BEVESTIG UIT")
                         : i18n::pick("CONFIRM UNLINK", "BEVESTIG ONTKOPPEL"),
                 confirmable, true);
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
    const char* detail = reason ? reason : i18n::pick("Ready", "Klaar");
    uint16_t color = reason ? p.label : p.ok;
    if (v.busy && !f.installing) {
        detail = v.message;
        color = p.accent;
    } else if (queued && (f.installing || v.failed || v.message[0])) {
        snprintf(buf, sizeof(buf), "%s%d%%  %s%s", !f.installing && !s.online ? "Offline   " : "",
                 v.percent, v.failed ? i18n::pick("Failed: ", "Mislukt: ") : "",
                 v.message[0] ? v.message : v.busy ? i18n::pick("Installing", "Installeren")
                                                   : i18n::pick("Queued", "In wachtrij"));
        detail = buf;
        color = v.failed ? p.warn : f.installing ? p.accent : p.fg;
    } else if (v.failed && !reason) {
        detail = i18n::pick("Ready to retry", "Klaar voor herkansing");
        color = p.warn;
    }
    text(c, b.x+56, b.y+52, 540, color, detail);
    if (enabled) press::outline(c, b.x, b.y, b.w, b.h, 10);
}

void drawUpdates(M5Canvas& c, const Palette& p, const Snapshot& f) {
    const auto& cache = f.cache;
    char buf[128];
    snprintf(buf, sizeof(buf), "SD: %s     %s: %s",
             cache.ready ? cache.cached : i18n::pick("No verified package", "Geen geverifieerd pakket"),
             cache.available ? i18n::pick("Available", "Beschikbaar") : i18n::pick("Latest", "Nieuwste"),
             cache.version[0] ? cache.version : "--");
    text(c, 24, 97, 680, p.fg, buf, true);
    text(c, 24, 131, 680, p.label,
         cache.message[0] ? cache.message
                          : i18n::pick("Download on Wi-Fi once. Install on standard sticks offline.",
                                       "Download eenmalig via Wi-Fi. Installeer offline op standaard sticks."));
    snprintf(buf, sizeof(buf), "%d%%", cache.percent);
    uint16_t targets[oars::MAX_SENSORS];
    REFRESH_ALL.draw(c, p, i18n::pick("REFRESH ALL", "ALLES VERVERSEN"),
                     page == Page::Updates && f.refreshTargets(targets) > 0);
    DOWNLOAD.draw(c, p, cache.busy ? buf : "DOWNLOAD", page == Page::Updates && f.canDownload());
    for (int i = 0; i < f.count; ++i) drawRow(c, p, f, i);
    uint16_t ids[oars::MAX_SENSORS];
    int n = f.queue(ids);
    const char* reason = f.blocked();
    if (f.refreshing) {
        text(c, 24, 514, 900, p.accent,
             i18n::pick("Reading firmware versions from linked sticks...",
                        "Firmwareversies van gekoppelde sticks ophalen..."), true);
        REVIEW.draw(c, p, i18n::pick("CANCEL QUEUE", "STOP WACHTRIJ"), true);
    } else if (f.installing) {
        text(c, 24, 514, 900, p.accent,
             i18n::pick("Installing one at a time. Keep the Tab5 and sticks powered on.",
                        "Installeert een voor een. Laat de Tab5 en sticks aan staan."), true);
        REVIEW.draw(c, p, i18n::pick("CANCEL QUEUE", "STOP WACHTRIJ"), true);
    } else if (page == Page::Review) {
        confirmable = !reason && n > 0 && !strcmp(reviewedVersion, cache.cached);
        snprintf(buf, sizeof(buf),
                 n == 1 ? i18n::pick("Install %s on %d checked stick?", "%s installeren op %d gekozen stick?")
                        : i18n::pick("Install %s on %d checked sticks?", "%s installeren op %d gekozen sticks?"),
                 reviewedVersion, n);
        text(c, 360, 514, 564, confirmable ? p.fg : p.warn,
             confirmable ? buf : reason ? reason : i18n::pick("Selection changed. Cancel and review again.",
                                                              "Selectie gewijzigd. Annuleer en controleer opnieuw."), true);
        INSTALL.draw(c, p, i18n::pick("CONFIRM INSTALL", "BEVESTIG INSTALLATIE"), confirmable, true);
        REVIEW.draw(c, p, i18n::pick("CANCEL", "ANNULEER"), true);
    } else {
        bool retry = false;
        for (int i = 0; i < f.count; ++i) if (selected[i] && f.rows[i].status.failed) retry = true;
        snprintf(buf, sizeof(buf),
                 retry ? i18n::pick("REVIEW RETRY (%d)", "OPNIEUW (%d)")
                       : i18n::pick("REVIEW (%d)", "CONTROLEER (%d)"),
                 n > 0 ? n : 0);
        REVIEW.draw(c, p, buf, !reason && n > 0, true);
        text(c, 24, 514, 900, notice || n < 0 ? p.warn : p.label,
             notice ? notice : reason ? reason
             : n < 0 ? i18n::pick("Uncheck unavailable sticks to continue.",
                                  "Vink niet-beschikbare sticks uit om door te gaan.")
                     : i18n::pick("Select linked sticks to install or retry. Updates run one at a time.",
                                  "Kies gekoppelde sticks om te installeren. Updates lopen een voor een."));
    }
}

void tapUpdates(int x, int y, const Snapshot& f) {
    if (f.installing || f.refreshing) {
        if (REVIEW.hit(x,y)) oarctl::cancel();
        return;
    }
    if (page == Page::Review && REVIEW.hit(x,y)) return show(Page::Updates);
    if (!f.idle) return;
    if (page == Page::Updates) {
        if (REFRESH_ALL.hit(x,y)) {
            uint16_t targets[oars::MAX_SENSORS];
            int count = f.refreshTargets(targets);
            if (!count) return;
            if (!oarctl::refresh(targets, count)) {
                notice = i18n::pick("Cannot refresh. Check Bluetooth and retry.",
                                    "Verversen mislukt. Controleer Bluetooth en probeer opnieuw.");
                return;
            }
            memset(batch, 0, sizeof(batch));
            memset(selected, 0, sizeof(selected));
            return;
        }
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
        } else notice = i18n::pick("Cannot start update. Check battery, connection and SD card.",
                                   "Kan update niet starten. Controleer accu, verbinding en SD-kaart.");
    }
}

void send(Action action, uint8_t hz = 0) {
    show(Page::Controls);
    if (!oarctl::request(id, action, hz))
        notice = i18n::pick("Request refused. Check the stick and try again.",
                            "Verzoek geweigerd. Controleer de stick en probeer opnieuw.");
    else {
        // Subsequent requests reuse this stick's message and progress fields.
        for (auto& target : batch) if (target == id) target = 0;
        if (action == Action::Status) checkedStick(side) = id;
        if (action == Action::Link) show(Page::Link);
    }
}
}  // namespace

void beginSeat() {
    checkedSticks[0] = checkedSticks[1] = 0;
    retryAt = 0;
}

void refreshSeat(const oars::SensorView& sensor, Side blade) {
    // A control connection can briefly interrupt the stick's advertisements.
    if (oarctl::busy()) return;
    auto& checked = checkedStick(blade);
    if (!sensor.online) {
        checked = 0;
        return;
    }
    if (!sensor.id || sensor.id == checked) return;
    if (retryAt && (int32_t)(millis() - retryAt) < 0) return;
    auto status = oarctl::view(sensor.id);
    if (!status.capable || !status.linked || metrics::view().state == metrics::State::Running ||
        logger::sessionOpen()) return;
    if (!oarctl::request(sensor.id, Action::Status)) {
        retryAt = millis() + 1500;
        return;
    }
    checked = sensor.id;
    for (auto& target : batch) if (target == sensor.id) target = 0;
}

bool visible() { return seat >= 0 || page == Page::Updates || page == Page::Review; }

void openUpdates() {
    seat = -1;
    id = 0;
    memset(selected, 0, sizeof(selected));
    show(Page::Updates);
}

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
    if (seat < 0 && page == Page::Updates) return close();
    if (page == Page::Link) oarctl::cancel();
    if (page == Page::Controls) {
        if (oarctl::busy()) oarctl::cancel();
        else close();
    } else show(page == Page::Review ? Page::Updates : Page::Controls);
}

void tap(int x, int y, const oars::View& sensors) {
    if (!drawn) return;
    Snapshot f(sensors);
    if (seat < 0) {
        notice = nullptr;
        return tapUpdates(x, y, f);
    }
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
    if (seat >= 0 && f.current < 0) {
        drawn = confirmable = false;
        text(c, 24, 110, 1232, p.warn,
             i18n::pick("Seat assignment changed. Go back and select the stick again.",
                        "Plekindeling gewijzigd. Ga terug en kies de stick opnieuw."));
        if (page == Page::Link) back();
        return;
    }
    if (page == Page::Link && !oarctl::busy() && oarctl::code(id) < 0) {
        if (f.rows[f.current].status.linked) checkedStick(side) = id; // Link already reads status.
        show(Page::Controls);
    }
    if (page == Page::Controls) {
        const auto& row = sensors.seat[seat];
        refreshSeat(side == Side::Port ? row.port : side == Side::Starboard ? row.starboard : row, side);
    }
    bool updates = page == Page::Updates || page == Page::Review;
    char title[72];
    if (seat < 0) snprintf(title, sizeof(title), "%s", i18n::pick("OARS SENSORS", "RIEMSENSOREN"));
    else if (compactTitle) snprintf(title, sizeof(title), i18n::pick("%s  /  Seat %d  /  %04X", "%s  /  Plek %d  /  %04X"),
                               updates ? "Firmware" : i18n::pick("Controls", "Bediening"), seat+1, id);
    else snprintf(title, sizeof(title), i18n::pick("%s   /   SEAT %d  %s   /   %04X", "%s   /   PLEK %d  %s   /   %04X"),
             updates ? "FIRMWARE" : i18n::pick("MANAGEMENT", "BEHEER"), seat+1, name(side), id);
    c.setTextDatum(middle_left);
    c.setFont(&fonts::FreeSansBold18pt7b);
    c.setTextColor(p.fg);
    c.drawString(title, 24, 40);
    c.drawFastHLine(0, 79, 1280, p.dim);
    if (seat >= 0 && (page == Page::Controls || page == Page::Updates))
        SWITCH.draw(c, p, updates ? i18n::pick("CONTROLS", "BEDIENING") : "FIRMWARE", f.idle);
    if (updates) drawUpdates(c, p, f);
    else if (page == Page::Controls) drawControls(c, p, f, f.rows[f.current]);
    else drawPrompt(c, p, f, f.rows[f.current]);
    drawn = true;
}
}  // namespace oarcontrolui
