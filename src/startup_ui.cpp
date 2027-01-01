#include "startup_ui.h"

#include "cloud.h"
#include "display_fb.h"
#include "hr.h"
#include "i18n.h"
#include "keyboard.h"
#include "net.h"
#include "oar_cache.h"
#include "oar_control.h"
#include "oar_control_ui.h"
#include "oar_setup.h"
#include "ota.h"
#include "ota_notes_ui.h"
#include "press_feedback.h"
#include "recordings.h"
#include "sessions_ui.h"
#include "settings.h"
#include "startup_flow.h"
#include "startup_oars.h"

namespace startup {
namespace {

constexpr int Y = 56, MID = 640, KEYS = 92;
constexpr int LEFT = 174, RIGHT = 654, WIDTH = 452, BUTTON_Y = 438, HEIGHT = 88;
constexpr int SENSOR_Y = 469;
constexpr uint16_t NAVY = 0x09eb, AQUA = 0x4e9c;
Flow flow;
M5Canvas* cv;
Palette pal;
char email[96] = "", owner[cloud::OWNER_MAX + 1] = "";
char notice[96] = "";
bool dirty = true, confirmPair = false, triedPair = false, verifying = false;
bool installTapped = false;  // the Welcome update pill was tapped, so a failure is shown on this screen
uint32_t sentAt = 0;
constexpr int ACTION_Y = 275;
enum class Task { Idle, Connecting, Checking, Uploading, Cleaning };
Task task = Task::Idle;
int candidates = 0, shortCount = 0, pending = 0, conflicts = 0;
int cleanIndex = 0, cleaned = 0, failed = 0;
bool checked = false, stopping = false;
enum class StravaTask { Idle, Checking, Starting };
StravaTask stravaTask = StravaTask::Idle;
uint32_t stravaLastPoll = 0;

struct PickerChip {
    int x, y, w, h;
    int kind;  // 0 = team, 1 = boat, 2 = member
    int id, clubId;
    bool hit(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
constexpr int MAX_PICKER_CHIPS = 64;
PickerChip pickerChips[MAX_PICKER_CHIPS];
int pickerChipCount = 0;

bool showUploadPicker() { return task == Task::Idle && checked && pending > 0 && cloud::teamCount() > 0; }

bool pickerCrewHas(const cloud::UploadMeta& m, int id) {
    for (int i = 0; i < m.crewCount; ++i)
        if (m.crewIds[i] == id) return true;
    return false;
}

void countSessions() {
    candidates = shortCount = 0;
    recordings::Info info;
    for (int i = 0; recordings::get(i, info); ++i) {
        if (info.shortSession()) ++shortCount;
        if (info.uploadable()) ++candidates;
    }
}

int uploadedCount() {
    int uploaded = 0;
    recordings::Info info;
    for (int i = 0; recordings::get(i, info); ++i)
        if (cloud::isUploaded(info.number)) ++uploaded;
    return uploaded;
}

bool sharedStartupPage() {
    return checked && task == Task::Idle && cloud::isSignedIn() &&
           (pending > 0 || shortCount > 0 || uploadedCount() > 0);
}

void syncSharedPage() {
    if (!sharedStartupPage()) {
        if (sessionsui::startupOpen()) sessionsui::leaveStartup();
        return;
    }
    if (!sessionsui::startupOpen()) sessionsui::enterStartup(pal, pending > 0);
}

bool offerSessions() { return shortCount || (candidates && cloud::isSignedIn()); }

// Only ask on startup when the account is signed in and not already linked on this device.
bool offerStrava() { return cloud::isSignedIn() && !settings::get().stravaIgnored && !cloud::stravaInfo().linked; }

// Draw into the existing canvas. Allocating and resampling a 72px sprite
// per line made a countdown redraw take longer than the refresh interval.
// Every surface is filled before its text, so the glyphs are drawn without a
// background and repeated one pixel apart for weight.
void label(const char* text, int x, int y, uint16_t color, int maxWidth, int px, bool bold = false) {
    cv->setTextDatum(middle_center);
    cv->setTextSize(1);
    cv->setTextColor(color);
    const auto* font = px >= 50 ? &fonts::DejaVu56 : px >= 32 ? &fonts::DejaVu40 :
                       px >= 22 ? &fonts::DejaVu24 : &fonts::DejaVu18;
    cv->setFont(font);
    while (cv->textWidth(text) > maxWidth && font != &fonts::DejaVu18) {
        font = font == &fonts::DejaVu56 ? &fonts::DejaVu40 :
               font == &fonts::DejaVu40 ? &fonts::DejaVu24 : &fonts::DejaVu18;
        cv->setFont(font);
    }
    // Headings and buttons are bold; running text only gets a single extra pixel.
    const int extra = bold || px >= 32 ? 2 : px >= 22 ? 1 : 0;
    const int width = cv->textWidth(text) + extra;
    if (width > maxWidth) cv->setTextSize(float(maxWidth) / width);
    for (int i = 0; i <= extra; ++i) cv->drawString(text, x - extra / 2 + i, y);
    cv->setTextSize(1);
}

void button(int x, const char* text, bool primary, int y = BUTTON_Y) {
    uint16_t bg = primary ? pal.accent : pal.btn;
    uint16_t fg = primary ? pal.bg : pal.btnText;
    if (press::touch.hit(x, y, WIDTH, HEIGHT)) {
        bg = press::touch.held ? press::INK : press::AQUA;
        fg = press::touch.held ? TFT_WHITE : press::INK;
    }
    cv->fillSmoothRoundRect(x, y, WIDTH, HEIGHT, 22, bg);
    label(text, x + WIDTH / 2, y + HEIGHT / 2, fg, WIDTH - 36, 32, true);
    press::outline(*cv, x, y, WIDTH, HEIGHT, 22);
}

// The four curves and catch marker from branding/logo.svg.
void logo(int cy, int scale) {
    int x = MID - 32 * scale, y = cy - 32 * scale;
    cv->fillSmoothRoundRect(x, y, 64 * scale, 64 * scale, 14 * scale, NAVY);
    float px = 8, py = 35;
    auto curve = [&](int ax, int ay, int bx, int by, int ex, int ey) {
        float sx = px, sy = py;
        for (int i = 1; i <= 16; i++) {
            float t = i / 16.0f, u = 1 - t;
            float nx = u*u*u*sx + 3*u*u*t*ax + 3*u*t*t*bx + t*t*t*ex;
            float ny = u*u*u*sy + 3*u*u*t*ay + 3*u*t*t*by + t*t*t*ey;
            cv->drawWideLine(x + px * scale, y + py * scale, x + nx * scale, y + ny * scale,
                             5 * scale, TFT_WHITE);
            px = nx;
            py = ny;
        }
    };
    curve(12, 35, 13, 49, 19, 49);
    curve(27, 49, 26, 17, 36, 17);
    curve(45, 17, 43, 35, 50, 35);
    curve(53, 35, 54, 39, 56, 43);
    cv->fillCircle(x + 19 * scale, y + 49 * scale, 5 * scale, AQUA);
}

void show(Page page) {
    press::touch.cancel();
    flow.page = page;
    dirty = true;
    notice[0] = '\0';
    switch (page) {
        case Page::Email: osk::start(email, sizeof(email) - 1, osk::Kind::Email); break;
        case Page::Code: osk::start("", 6, osk::Kind::Code); break;
        case Page::Name: osk::start("", cloud::OWNER_MAX); break;
        case Page::Welcome:
            // The sign-in picker may have kept a station open across code entry.
            if (net::connected() && !net::transferring()) net::disconnect();
            flow.since = millis();
            confirmPair = triedPair = false;
            break;
        case Page::Sessions:
            if (!checked && candidates && cloud::isSignedIn() &&
                (net::connected() || net::state() == net::State::Connecting)) task = Task::Connecting;
            break;
        case Page::Strava:
            // Refresh the server's view of the link. Skip while radio is unavailable or a job is running.
            stravaTask = StravaTask::Idle;
            if (!cloud::stravaInfo().linked && cloud::isSignedIn() &&
                (net::connected() || (net::hasStoredNetwork() && net::state() != net::State::Failed &&
                                      !cloud::sessionCheckInterrupted())) &&
                cloud::stravaAction("status")) {
                stravaTask = StravaTask::Checking;
                stravaLastPoll = millis();
            }
            break;
        default: break;
    }
}

// Explicit Home skips optional setup. Network transfers release the radio asynchronously.
void sessionsHome() {
    if (task == Task::Cleaning || sessionsui::startupCleaning()) return;
    cloud::cancelCheck();
    task = Task::Idle;
    sessionsui::leaveStartup();
    press::touch.cancel();
    flow.home();
    net::disconnect();
}

// Only automatic completion offers Strava.
void finishSessions() {
    sessionsui::leaveStartup();
    if (offerStrava()) show(Page::Strava);
    else {
        // A background check must not strand Continue on the Updates page.
        press::touch.cancel();
        flow.page = Page::Done;
        net::disconnect();
    }
}

void openWifi(Page next) {
    press::touch.cancel();
    flow.wifi(next);
    if (net::connected()) {
        flow.connected();
        show(flow.page);
    } else if (net::hasStoredNetwork() && net::state() != net::State::Failed) {
        net::connect(nullptr, nullptr, Serial);
    }
}

bool canResend() { return millis() - sentAt >= 30000; }

void submit(bool verify) {
    if (!net::connected()) {
        openWifi(flow.page);
        return;
    }
    verifying = verify;
    flow.waiting = verify ? cloud::verifyCode(email, osk::text()) : cloud::requestCode(email);
    if (!flow.waiting) strcpy(notice, i18n::pick("Couldn't start. Please try again.", "Kon niet starten. Probeer opnieuw."));
    else notice[0] = '\0';
}

void drawKeys() {
    const char* action = flow.page == Page::Name ? i18n::pick("CONTINUE", "VERDER")
                       : flow.page == Page::Code ? i18n::pick("VERIFY", "CONTROLEER")
                                                 : i18n::pick("SEND CODE", "STUUR CODE");
    osk::draw(*cv, KEYS, pal, action);
}

void drawEditor() {
    if (flow.waiting) {
        logo(185, 2);
        label(verifying ? i18n::pick("Signing you in...", "Inloggen...")
                        : i18n::pick("Sending your code...", "Code wordt verstuurd..."),
              MID, 330, pal.fg, 1160, 46);
        return;
    }
    bool code = flow.page == Page::Code;
    bool name = flow.page == Page::Name;
    label(name ? i18n::pick("What should we call you?", "Hoe mogen we je noemen?")
               : code ? i18n::pick("Check your email", "Controleer je e-mail")
                      : i18n::pick("Sign up or sign in", "Aanmelden of inloggen"),
          MID, 24, pal.fg, 740, 40);
    if (code && canResend()) {
        cv->fillSmoothRoundRect(1010, 0, 230, 64, 16, pal.btn);
        label(i18n::pick("Resend code", "Code opnieuw"), 1125, 32, pal.btnText, 204, 26, true);
        press::outline(*cv, 1010, 0, 230, 64, 16);
    }
    char help[160];
    if (name) strcpy(help, i18n::pick("OpenRowCoach greeting only. Tap Back to skip.",
                                      "Alleen voor de begroeting. Tik op Terug om over te slaan."));
    else if (code) snprintf(help, sizeof(help), i18n::pick("Enter the 6-digit code sent to %s",
                                                           "Voer de 6-cijferige code in die naar %s is gestuurd"), email);
    else strcpy(help, i18n::pick("Enter your email. We'll send a 6-digit code. No password needed.",
                                 "Voer je e-mail in. We sturen een 6-cijferige code. Geen wachtwoord nodig."));
    label(notice[0] ? notice : help, MID, 73, notice[0] ? pal.warn : pal.label, 1180, 26);
    drawKeys();
}

void modeButton(int x, bool advanced) {
    bool selected = settings::get().advanced == advanced;
    bool down = press::touch.hit(x, MODE_Y, MODE_W, MODE_H);
    uint16_t bg = down ? press::INK : selected ? pal.accent : pal.btn;
    uint16_t fg = down ? TFT_WHITE : selected ? pal.bg : pal.btnText;
    cv->fillSmoothRoundRect(x, MODE_Y, MODE_W, MODE_H, 24, bg);
    label(advanced ? i18n::pick("Advanced mode", "Uitgebreide modus")
                   : i18n::pick("Standard mode", "Standaardmodus"),
          x + MODE_W / 2, MODE_Y + 44, fg, MODE_W - 36, 38, bg);
    label(advanced ? i18n::pick("Oar sensors, coaching and graphs", "Riemsensoren, coaching en grafieken")
                   : i18n::pick("Home, Map and Sessions", "Home, Kaart en Sessies"),
          x + MODE_W / 2, MODE_Y + 94, fg, MODE_W - 40, 26, bg);
    press::outline(*cv, x, MODE_Y, MODE_W, MODE_H, 24);
}

constexpr int UPDATE_X = 970, UPDATE_Y = 16, UPDATE_W = 286, UPDATE_H = 48;

// Top-right pill on the Welcome screen, shown when a newer firmware was found at boot.
void drawUpdatePill() {
    char ver[24], lbl[48];
    ota::availableVersion(ver, sizeof(ver));
    snprintf(lbl, sizeof(lbl), "Update v%s", ver);
    cv->fillRoundRect(UPDATE_X, UPDATE_Y, UPDATE_W, UPDATE_H, 12, pal.accent);
    cv->setFont(&fonts::FreeSansBold12pt7b);
    cv->setTextDatum(middle_center);
    cv->setTextColor(pal.bg);
    cv->drawString(lbl, UPDATE_X + UPDATE_W / 2, UPDATE_Y + UPDATE_H / 2);
}

void drawWelcome() {
    logo(36, 1);
    char greeting[96], status[96];
    const char* hello = flow.returning ? i18n::pick("Welcome back", "Welkom terug") : i18n::pick("Welcome", "Welkom");
    snprintf(greeting, sizeof(greeting), "%s%s%s!", hello, owner[0] ? ", " : "", owner);
    label(greeting, MID, 107, pal.fg, 1180, 48);
    if (ota::installing()) {
        // The update owns the screen until the device restarts.
        snprintf(status, sizeof(status), i18n::pick("Installing firmware update... %d%%", "Firmware-update installeren... %d%%"), ota::progressPct());
        label(status, MID, 240, pal.accent, 1160, 40);
        return;
    }
    if (ota::updateAvailable()) drawUpdatePill();
    char otaStatus[96] = "";
    bool otaErr = false;
    ota::status(otaStatus, sizeof(otaStatus), otaErr);
    const auto& s = settings::get();
    if (flow.autoStart(s.modeChosen, hr::pairing())) {
        snprintf(status, sizeof(status),
                 i18n::pick("Starting in %s mode in %lu s. Tap either mode to start now.",
                            "Start in %s modus over %lu s. Tik op een modus om direct te starten."),
                 s.advanced ? i18n::pick("Advanced", "Uitgebreide") : i18n::pick("Standard", "Standaard"),
                 (unsigned long)flow.secondsLeft(millis()));
    } else strcpy(status, i18n::pick("Choose a mode to start.", "Kies een modus om te starten."));
    if (installTapped && otaErr && otaStatus[0]) label(otaStatus, MID, 164, pal.warn, 1160, 27);
    else label(status, MID, 164, pal.label, 1160, 27);
    modeButton(MODE_LEFT, false);
    modeButton(MODE_RIGHT, true);

    auto sensor = hr::get();
    bool paired = hr::hasSaved(), online = sensor.state == hr::State::Connected;
    const char* name = sensor.name[0] ? sensor.name : i18n::pick("Heart rate sensor", "Hartslagsensor");
    const char* hint;
    const char* action = nullptr;
    if (hr::wifiPaused()) {
        strcpy(status, i18n::pick("Bluetooth paused for Wi-Fi", "Bluetooth gepauzeerd voor Wi-Fi"));
        hint = i18n::pick("Sensor search resumes automatically.", "Zoeken naar sensoren gaat vanzelf verder.");
    } else if (hr::pairing()) {
        strcpy(status, i18n::pick("Looking for a heart rate sensor...", "Zoeken naar hartslagsensor..."));
        hint = i18n::pick("Keep your strap or watch close to OpenRowCoach.", "Houd je borstband of horloge dicht bij OpenRowCoach.");
    } else if (online) {
        if (sensor.bpm) snprintf(status, sizeof(status), "%s   /   %d bpm", name, sensor.bpm);
        else snprintf(status, sizeof(status), i18n::pick("%s connected", "%s verbonden"), name);
        hint = sensor.bpm ? i18n::pick("Heart rate connected. You're ready to row.", "Hartslag verbonden. Klaar om te roeien.")
                          : i18n::pick("Waiting for the first reading.", "Wachten op de eerste meting.");
    } else if (confirmPair) {
        snprintf(status, sizeof(status), i18n::pick("Replace %s?", "%s vervangen?"), name);
        hint = i18n::pick("The strongest nearby sensor will replace your saved sensor.",
                          "De sterkste sensor in de buurt vervangt je opgeslagen sensor.");
        action = i18n::pick("Pair new sensor", "Nieuwe koppelen");
    } else if (paired) {
        snprintf(status, sizeof(status), "%s %s",
                 sensor.state == hr::State::Connecting ? i18n::pick("Connecting to", "Verbinden met")
                                                       : i18n::pick("Looking for", "Zoeken naar"),
                 name);
        hint = triedPair && !hr::pairFound()
                   ? i18n::pick("No new sensor found. Your saved sensor is still paired.",
                                "Geen nieuwe sensor gevonden. Je opgeslagen sensor blijft gekoppeld.")
                   : i18n::pick("You can start rowing while we reconnect.",
                                "Je kunt alvast roeien terwijl we opnieuw verbinden.");
        action = i18n::pick("Pair another", "Andere koppelen");
    } else {
        strcpy(status, triedPair ? i18n::pick("No sensor found", "Geen sensor gevonden")
                                 : i18n::pick("Add heart rate?", "Hartslag toevoegen?"));
        hint = i18n::pick("Put on your chest strap or turn on heart rate broadcasting on your watch.",
                          "Doe je borstband om of zet hartslag uitzenden aan op je horloge.");
        action = triedPair ? i18n::pick("Try again", "Opnieuw") : i18n::pick("Pair sensor", "Sensor koppelen");
    }
    label(status, MID, 388, online ? pal.ok : pal.accent, 1150, 34);
    label(hint, MID, 434, pal.label, 1170, 25);
    if (action) {
        button(confirmPair ? LEFT : MID - WIDTH / 2, action, false, SENSOR_Y);
        if (confirmPair) button(RIGHT, i18n::pick("Keep current", "Huidige houden"), true, SENSOR_Y);
    } else label(i18n::pick("Swipe down from the top for Settings.", "Veeg van boven omlaag voor Instellingen."),
                 MID, 514, pal.label, 1140, 26);
}

// The Wi-Fi boot check reads the device manifest and signed sensor release.
// Use the radio only after that transfer ends. Never start a download here.
bool checkFirmware = false, queriedSticks = false, netAtBoot = false;
void checkSticks() {
    static uint32_t lastAttempt = 0;
    if (queriedSticks || millis() - lastAttempt < 500 || checkFirmware || ota::busy() || oarctl::busy() || hr::pairing() ||
        hr::wifiPaused() || net::transferring() || oarcontrolui::visible() || ota_notes_ui::visible()) return;
    lastAttempt = millis();
    auto cache = oarcache::view();
    if (cache.busy || (!cache.version[0] && !cache.ready)) return;
    const auto sensors = oars::view();
    const oarsetup::List list(sensors);
    uint16_t ids[oars::MAX_SENSORS];
    int n = 0;
    for (int i = 0; i < list.count; ++i) {
        const auto& s = *list.rows[i].sensor;
        if (!s.online) continue;
        auto ctl = oarctl::view(s.id);
        if (ctl.capable && ctl.linked) ids[n++] = s.id;
    }
    if (n) {
        queriedSticks = oarctl::refresh(ids, n);
        dirty = true;
    }
}

void updateButton(int i, const char* title, bool highlight) {
    int x = updateX(i);
    uint16_t bg = highlight ? pal.accent : pal.btn;
    cv->fillSmoothRoundRect(x, UPDATE_BUTTON_Y, UPDATE_BUTTON_W, UPDATE_BUTTON_H, 16, bg);
    label(title, x + UPDATE_BUTTON_W/2, UPDATE_BUTTON_Y+38,
          highlight ? pal.bg : pal.btnText, UPDATE_BUTTON_W-24, 29, true);
    press::outline(*cv, x, UPDATE_BUTTON_Y, UPDATE_BUTTON_W, UPDATE_BUTTON_H, 16);
}

void drawUpdates() {
    if (oarcontrolui::visible()) {
        oarcontrolui::draw(*cv, pal, oars::view());
        if (oarcontrolui::canBack()) {
            cv->fillRoundRect(996, 8, 260, 64, 12, pal.btn);
            label(i18n::pick("Back", "Terug"), 1126, 40, pal.btnText, 230, 28, true);
        }
        return;
    }
    char buf[160], remote[32], status[96];
    bool error = false;
    ota::status(status, sizeof(status), error);
    if (ota::installing()) {
        snprintf(buf, sizeof(buf), i18n::pick("Updating OpenRowCoach   %d%%", "OpenRowCoach bijwerken   %d%%"), ota::progressPct());
        label(buf, MID, 220, pal.accent, 1180, 48);
        label(i18n::pick("Keep the tablet powered on.", "Laat de tablet aan."), MID, 310, pal.fg, 1150, 32);
        return;
    }
    const auto cache = oarcache::view();
    const bool checking = checkFirmware || ota::busy();
    const bool available = ota::updateAvailable();
    ota::availableVersion(remote, sizeof(remote));
    label(i18n::pick("Firmware updates", "Firmware-updates"), MID, 32, pal.fg, 1180, 40);
    auto card = [&](int x, const char* title, const char* detail, bool highlight) {
        cv->fillSmoothRoundRect(x, 65, 600, 94, 15, pal.btn);
        label(title, x+300, 91, pal.btnText, 560, 29, true);
        label(detail, x+300, 131, highlight ? pal.accent : pal.label, 566, 25);
    };
    const char* waiting = i18n::pick("Checking...", "Controleren...");
    const char* offline = i18n::pick("Not checked", "Niet gecontroleerd");
    if (available) snprintf(buf, sizeof(buf), i18n::pick("v%s available   (installed v%s)", "v%s beschikbaar   (nu v%s)"), remote, ota::currentVersion());
    else if (remote[0]) snprintf(buf, sizeof(buf), i18n::pick("Up to date   v%s", "Actueel   v%s"), ota::currentVersion());
    else snprintf(buf, sizeof(buf), "%s   (v%s)", offline, ota::currentVersion());
    card(28, "OpenRowCoach", checking ? waiting : error && status[0] ? status : buf, available);

    const auto sensors = oars::view();
    const oarsetup::List list(sensors);
    const char* version = cache.version[0] ? cache.version : cache.cached;
    int known = 0, older = 0;
    for (int i = 0; i < list.count; ++i) {
        const auto& s = *list.rows[i].sensor;
        auto ctl = oarctl::view(s.id);
        if (!s.online || !ctl.capable || !ctl.known || !ctl.ota || ctl.calibration || !ctl.linked) continue;
        ++known;
        if (version[0] && oarpkg::newer(version, ctl.version)) ++older;
    }
    if (version[0]) {
        const char* source = cache.version[0] ? i18n::pick("Latest", "Nieuwste") : "SD";
        if (known) snprintf(buf, sizeof(buf), i18n::pick("%s v%s   /   %d of %d checked need an update",
                                                         "%s v%s   /   %d van %d gecontroleerde verouderd"), source, version, older, known);
        else snprintf(buf, sizeof(buf), "%s v%s   /   %s", source, version,
                      !list.active ? i18n::pick("No sensors online", "Geen sensoren online") : offline);
    } else snprintf(buf, sizeof(buf), "%s", cache.message[0] ? cache.message : offline);
    card(652, i18n::pick("Oars Sensors", "Riemsensoren"),
         checking || cache.busy || (!known && oarctl::busy()) ? waiting : buf, older || cache.available);

    // The release manifest contains a single list shared by the tablet and sticks.
    bool changes = available || ((older || cache.available) && remote[0] && !strcmp(version, remote));
    int count = changes ? ota::noteCount() : 0;
    if (count) {
        cv->setTextDatum(middle_left);
        cv->setTextSize(1);
        for (int i = 0; i < count && i < 6; ++i) {
            ota::note(i, buf, sizeof(buf));
            cv->setFont(&fonts::FreeSans12pt7b);
            if (cv->textWidth(buf) > 1160) cv->setFont(&fonts::FreeSans9pt7b);
            cv->setTextColor(pal.fg);
            cv->fillCircle(54, 185+i*31, 4, pal.accent);
            cv->drawString(buf, 73, 185+i*31);
        }
    } else {
        label(checking ? i18n::pick("Looking for new releases...", "Nieuwe versies zoeken...") :
              changes ? i18n::pick("No release notes supplied.", "Geen toelichting beschikbaar.") :
              i18n::pick("Review updates when you have time ashore.", "Bekijk updates als je aan de wal tijd hebt."),
              MID, 246, pal.label, 1170, 29);
    }
    label(i18n::pick("Updates are important. About to row? Please update afterwards.",
                     "Updates zijn belangrijk. Ga je zo roeien? Werk dan na de training bij."),
          MID, 382, pal.accent, 1210, 29);
    label(i18n::pick("If an update fails, you may be unable to use the device for this session.",
                     "Als een update mislukt, kun je het apparaat deze training mogelijk niet gebruiken."),
          MID, 417, pal.fg, 1210, 25);
    const char* hint = flow.review == Review::Tablet
        ? i18n::pick("Checking tablet update... Tap Continue to skip.", "Tabletupdate controleren... Tik op Verder om over te slaan.")
        : flow.review == Review::Sensors
        ? i18n::pick("Opening sensor updates after checks... Tap Continue to skip.", "Sensorupdates openen na controle... Tik op Verder om over te slaan.")
        : notice[0] ? notice
        : i18n::pick("Tap notes to pause. Choose an update below, then confirm to install.", "Tik op de uitleg om te pauzeren. Kies een update en bevestig de installatie.");
    label(hint, MID, 450, pal.label, 1190, 21);
    updateButton(0, flow.review == Review::Tablet ? waiting :
                    available || checking ? i18n::pick("Update tablet", "Tablet bijwerken")
                                         : i18n::pick("Check again", "Opnieuw controleren"), available || flow.review == Review::Tablet);
    updateButton(1, flow.review == Review::Sensors ? i18n::pick("Opening...", "Openen...")
                                                   : i18n::pick("Update sensors", "Sensoren bijwerken"),
                 older || cache.available || flow.review == Review::Sensors);
    if (flow.interacted) strcpy(buf, i18n::pick("Continue", "Verder"));
    else snprintf(buf, sizeof(buf), i18n::pick("Continue in %lu s", "Verder over %lu s"), (unsigned long)flow.secondsLeft(millis()));
    updateButton(2, buf, !available && !older && !cache.available);
}

void continueWelcome(bool automatic = false) {
    if (flow.offerOars(settings::get().advanced)) {
        oarsetup::begin(automatic);
        show(Page::Oars);
        return;
    }
    if (flow.page == Page::Oars && !oarsetup::leave()) return;
    // A first sign-in can save Wi-Fi after the splash check was scheduled.
    if (!netAtBoot && net::hasStoredNetwork()) checkFirmware = true;
    flow.updates(millis());
    queriedSticks = false;
    show(Page::Updates);
}

void continueUpdates() {
    flow.leaveUpdates();
    checkFirmware = false;
    if (queriedSticks && oarctl::busy()) oarctl::cancel();
    if (!offerSessions()) {
        finishSessions();
        return;
    }
    bool join = flow.autoCheck(net::hasStoredNetwork(), cloud::sessionCheckInterrupted());
    show(Page::Sessions);
    if (candidates && cloud::isSignedIn() && !net::connected()) {
        if (join) task = Task::Connecting;
        else if (cloud::sessionCheckInterrupted())
            strcpy(notice, i18n::pick("Wi-Fi was interrupted. You can retry or row offline.",
                                      "Wi-Fi is onderbroken. Probeer opnieuw of roei offline."));
    }
}

void updateSessions(bool pressed) {
    if (task == Task::Connecting) {
        if (hr::pairing() || ota::busy() || oarctl::busy()) return;
        // The cloud worker's Transfer waits for BLE startup and pauses scans
        // before requesting Wi-Fi. Never bring up both C6 clients in parallel.
        if (cloud::checkSessions()) task = Task::Checking;
        else {
            task = Task::Idle;
            strcpy(notice, i18n::pick("Couldn't check your sessions. Try connecting again.",
                                      "Kon je sessies niet controleren. Probeer opnieuw."));
        }
        dirty = true;
    } else if (task == Task::Checking || task == Task::Uploading) {
        if (cloud::busy() || pressed) return;
        bool error;
        cloud::status(notice, sizeof(notice), error);
        checked = !error;
        pending = cloud::pendingUploads();
        conflicts = cloud::uploadConflicts();
        bool initial = task == Task::Checking;
        task = Task::Idle;
        if (initial && checked) {
            notice[0] = '\0';
            if (!pending && !conflicts && !shortCount && !uploadedCount()) finishSessions();
        }
        syncSharedPage();
        dirty = true;
    } else if (task == Task::Cleaning) {
        recordings::Info info;
        while (recordings::get(cleanIndex, info)) {
            int index = cleanIndex++;
            if (!info.shortSession()) continue;
            if (recordings::removeShort(index)) {
                cloud::forgetSession(info.number);
                ++cleaned;
            } else ++failed;
            return;  // service the main loop between recordings
        }
        recordings::scan();
        countSessions();
        pending = cloud::pendingUploads();
        conflicts = cloud::uploadConflicts();
        if (failed) {
            checked = false;
            snprintf(notice, sizeof(notice),
                     i18n::pick("Removed %d. Couldn't fully remove %d. Check the SD card.",
                                "%d verwijderd. Kon %d niet volledig verwijderen. Controleer de SD-kaart."),
                     cleaned, failed);
        } else snprintf(notice, sizeof(notice),
                        i18n::pick("Removed %d from the SD card.", "%d verwijderd van de SD-kaart."), cleaned);
        task = Task::Idle;
        dirty = true;
    }
}

void drawSessions() {
    constexpr int center = MID - WIDTH / 2;
    char text[128];
    syncSharedPage();
    if (sessionsui::startupOpen()) {
        if (sessionsui::takeStartupHome()) {
            sessionsHome();
            return;
        }
        sessionsui::drawStartup(true);
        dirty = false;
        return;
    }
    if (ota::installing()) {
        char st[96];
        bool err = false;
        ota::status(st, sizeof(st), err);
        label(i18n::pick("Installing firmware update", "Firmware-update installeren"), MID, 114, pal.fg, 1170, 49);
        snprintf(text, sizeof(text), "%d%%", ota::progressPct());
        label(text, MID, 230, pal.accent, 1100, 52);
        label(st[0] ? st : i18n::pick("Keep OpenRowCoach on. It will restart when done.",
                                      "Laat OpenRowCoach aan. Hij start opnieuw op als het klaar is."),
              MID, 328, err ? pal.warn : pal.label, 1160, 28);
        return;
    }
    auto drawOtaPill = [&]() {
        if (task != Task::Idle || !ota::updateAvailable()) return;
        char ver[24], lbl[48];
        ota::availableVersion(ver, sizeof(ver));
        snprintf(lbl, sizeof(lbl), "Update v%s", ver);
        cv->fillRoundRect(970, 16, 286, 48, 12, pal.accent);
        cv->setFont(&fonts::FreeSansBold12pt7b);
        cv->setTextDatum(middle_center);
        cv->setTextColor(pal.bg);
        cv->drawString(lbl, 970 + 143, 16 + 24);
    };
    if (flow.page == Page::ConfirmCleanup) {
        snprintf(text, sizeof(text),
                 shortCount == 1 ? i18n::pick("Delete %d short session?", "%d korte sessie verwijderen?")
                                 : i18n::pick("Delete %d short sessions?", "%d korte sessies verwijderen?"),
                 shortCount);
        label(text, MID, 96, pal.fg, 1160, 52);
        label(i18n::pick("This permanently removes recordings under 30 seconds from this SD card.",
                         "Dit verwijdert opnames onder 30 seconden definitief van deze SD-kaart."),
              MID, 199, pal.label, 1160, 29);
        label(i18n::pick("This includes sessions you haven't uploaded.",
                         "Dit geldt ook voor sessies die nog niet zijn geupload."),
              MID, 265, pal.warn, 1160, 32);
        label(i18n::pick("Copies in the analysis app will stay there.",
                         "Kopieen in de analyse-app blijven bewaard."),
              MID, 328, pal.label, 1160, 28);
        button(LEFT, i18n::pick("Cancel", "Annuleer"), false);
        button(RIGHT, i18n::pick("Delete from SD card", "Verwijder van SD-kaart"), true);
        return;
    }
    if (task == Task::Cleaning || task == Task::Uploading) {
        bool upload = task == Task::Uploading;
        label(upload ? i18n::pick("Uploading to the analysis app", "Uploaden naar de analyse-app")
                     : i18n::pick("Cleaning up short sessions", "Korte sessies opruimen"),
              MID, 114, pal.fg, 1170, 49);
        if (upload) {
            int number = cloud::uploadingNumber();
            if (number < 0) strcpy(text, i18n::pick("Preparing Wi-Fi...", "Wi-Fi voorbereiden..."));
            else snprintf(text, sizeof(text), "S%04d   /   %d%%", number, cloud::progressPct());
        } else snprintf(text, sizeof(text), i18n::pick("%d of %d", "%d van %d"), cleaned + failed, shortCount);
        label(text, MID, 230, pal.accent, 1100, 43);
        label(i18n::pick("Keep OpenRowCoach on and leave the SD card in place.",
                         "Laat OpenRowCoach aan en haal de SD-kaart er niet uit."),
              MID, 323, pal.label, 1160, 28);
        if (upload) button(center, stopping ? i18n::pick("Stopping...", "Stoppen...")
                                            : i18n::pick("Stop after this session", "Stop na deze sessie"), false);
        return;
    }
    if (showUploadPicker()) {
        pickerChipCount = 0;
        label(i18n::pick("Your sessions", "Jouw sessies"), MID, 20, pal.fg, 1100, 42);
        drawOtaPill();
        snprintf(text, sizeof(text),
                 pending == 1 ? i18n::pick("%d session ready to upload to the analysis app.",
                                           "%d sessie klaar om te uploaden naar de analyse-app.")
                              : i18n::pick("%d sessions ready to upload to the analysis app.",
                                           "%d sessies klaar om te uploaden naar de analyse-app."),
                 pending);
        label(text, MID, 72, pal.ok, 1160, 26);

        cloud::UploadMeta meta = cloud::uploadMeta();
        const auto* picker = cloud::teamPicker(meta);

        constexpr int PICK_BOTTOM = 434;
        auto drawChip = [&](int& cx, int& cy, int maxY, const char* txt, bool selected, int kind, int id, int clubId) {
            cv->setFont(&fonts::FreeSans12pt7b);
            int tw = cv->textWidth(txt);
            int cw = std::min(320, std::max(88, tw + 28));
            constexpr int CH = 40, GAP = 10;
            if (cx + cw > 1256) {
                cx = 24;
                cy += CH + GAP;
            }
            if (cy + CH > maxY) return;
            cv->fillRoundRect(cx, cy, cw, CH, 10, selected ? pal.accent : pal.btn);
            cv->drawRoundRect(cx, cy, cw, CH, 10, selected ? pal.accent : pal.dim);
            cv->setTextDatum(middle_center);
            cv->setTextColor(selected ? pal.bg : pal.fg);
            cv->setClipRect(cx + 6, cy, cw - 12, CH);
            cv->drawString(txt, cx + cw / 2, cy + CH / 2);
            cv->clearClipRect();
            if (pickerChipCount < MAX_PICKER_CHIPS)
                pickerChips[pickerChipCount++] = {cx, cy, cw, CH, kind, id, clubId};
            cx += cw + GAP;
        };

        int py = 110;
        cv->setFont(&fonts::FreeSansBold9pt7b);
        cv->setTextDatum(top_left);
        cv->setTextColor(pal.label);
        cv->drawString(i18n::pick("TEAM", "PLOEG"), 24, py);
        py += 20;
        int cx = 24;
        drawChip(cx, py, PICK_BOTTOM - 120, i18n::pick("Personal", "Persoonlijk"), meta.teamId == 0, 0, 0, 0);
        for (int i = 0; picker && i < picker->count; ++i) {
            const auto& t = picker->options[i];
            bool sel = (meta.teamId == t.id && meta.clubId == t.clubId);
            drawChip(cx, py, PICK_BOTTOM - 120, t.name, sel, 0, t.id, t.clubId);
        }
        py += 50;

        if (picker && picker->hasSelection) {
            const auto& activeTeam = picker->selected;
            cv->setFont(&fonts::FreeSansBold9pt7b);
            cv->setTextDatum(top_left);
            cv->setTextColor(pal.label);
            cv->drawString(i18n::pick("BOAT", "BOOT"), 24, py);
            py += 20;
            cx = 24;
            drawChip(cx, py, PICK_BOTTOM - 65, i18n::pick("None", "Geen"), meta.boatId == 0, 1, 0, activeTeam.clubId);
            for (int i = 0; i < activeTeam.boatCount; ++i) {
                char bname[60];
                if (activeTeam.boats[i].extra[0])
                    snprintf(bname, sizeof(bname), "%s (%s)", activeTeam.boats[i].name, activeTeam.boats[i].extra);
                else
                    strlcpy(bname, activeTeam.boats[i].name, sizeof(bname));
                drawChip(cx, py, PICK_BOTTOM - 65, bname, meta.boatId == activeTeam.boats[i].id, 1,
                         activeTeam.boats[i].id, activeTeam.clubId);
            }
            py += 50;

            cv->setFont(&fonts::FreeSansBold9pt7b);
            cv->setTextDatum(top_left);
            cv->setTextColor(pal.label);
            cv->drawString(i18n::pick("ROWERS (TAP TO SELECT)", "ROEIERS (TIK OM TE KIEZEN)"), 24, py);
            py += 20;
            cx = 24;
            for (int i = 0; i < activeTeam.memberCount; ++i) {
                bool sel = pickerCrewHas(meta, activeTeam.members[i].id);
                drawChip(cx, py, PICK_BOTTOM, activeTeam.members[i].name, sel, 2, activeTeam.members[i].id,
                         activeTeam.clubId);
            }
        }

        snprintf(text, sizeof(text), i18n::pick("Upload all (%d)", "Upload alles (%d)"), pending);
        if (shortCount) {
            char cleanLbl[48];
            snprintf(cleanLbl, sizeof(cleanLbl), i18n::pick("Clean up (%d)", "Opruimen (%d)"), shortCount);
            button(LEFT, cleanLbl, false, 444);
            button(RIGHT, text, true, 444);
            button(center, i18n::pick("Go to Home", "Naar Home"), false, 544);
        } else {
            button(LEFT, i18n::pick("Go to Home", "Naar Home"), false, 444);
            button(RIGHT, text, true, 444);
        }
        return;
    }
    pickerChipCount = 0;
    label(i18n::pick("Your sessions", "Jouw sessies"), MID, 62, pal.fg, 1100, 52);
    drawOtaPill();
    const char* action = nullptr;
    char actionText[64];
    if (task == Task::Connecting || task == Task::Checking)
        strcpy(text, hr::pairing() ? i18n::pick("Finishing sensor pairing...", "Sensorkoppeling afronden...")
                     : net::connected() ? i18n::pick("Checking the analysis app...", "Analyse-app controleren...")
                                        : i18n::pick("Connecting to Wi-Fi...", "Verbinden met Wi-Fi..."));
    else if (!candidates) strcpy(text, i18n::pick("No sessions available to upload.", "Geen sessies om te uploaden."));
    else if (!cloud::isSignedIn()) {
        strcpy(text, i18n::pick("Sign in to check for uploads.", "Log in om uploads te controleren."));
        action = i18n::pick("Sign in", "Inloggen");
    } else if (!checked) {
        strcpy(text, i18n::pick("Connect to check the analysis app.", "Verbind om de analyse-app te controleren."));
        action = net::connected() ? i18n::pick("Check again", "Opnieuw checken") : i18n::pick("Connect Wi-Fi", "Verbind Wi-Fi");
    } else if (pending) {
        snprintf(text, sizeof(text),
                 pending == 1 ? i18n::pick("%d session ready to upload to the analysis app.",
                                           "%d sessie klaar om te uploaden naar de analyse-app.")
                              : i18n::pick("%d sessions ready to upload to the analysis app.",
                                           "%d sessies klaar om te uploaden naar de analyse-app."),
                 pending);
        snprintf(actionText, sizeof(actionText), i18n::pick("Upload all (%d)", "Upload alles (%d)"), pending);
        action = actionText;
    } else strcpy(text, conflicts ? i18n::pick("No other sessions to upload.", "Geen andere sessies om te uploaden.")
                                  : i18n::pick("Your sessions are up to date.", "Je sessies zijn up-to-date."));
    label(text, MID, 148, pal.fg, 1160, 34);
    if (notice[0]) label(notice, MID, 210, pal.label, 1160, 26);
    else if (conflicts) {
        snprintf(text, sizeof(text),
                 i18n::pick("Skipped %d with matching numbers but unverified start times.",
                            "%d overgeslagen met gelijke nummers maar ongeverifieerde starttijden."),
                 conflicts);
        label(text, MID, 210, pal.warn, 1160, 26);
    } else if (shortCount) {
        snprintf(text, sizeof(text),
                 shortCount == 1 ? i18n::pick("%d recording under 30 seconds on your SD card.",
                                              "%d opname onder 30 seconden op je SD-kaart.")
                                 : i18n::pick("%d recordings under 30 seconds on your SD card.",
                                              "%d opnames onder 30 seconden op je SD-kaart."),
                 shortCount);
        label(text, MID, 210, pal.label, 1160, 27);
    }
    if (task == Task::Idle) {
        if (shortCount) {
            snprintf(text, sizeof(text), i18n::pick("Clean up (%d)", "Opruimen (%d)"), shortCount);
            button(action ? LEFT : center, text, false, ACTION_Y);
        }
        if (action) button(shortCount ? RIGHT : center, action, true, ACTION_Y);
    }
    button(center, i18n::pick("Go to Home", "Naar Home"), false);
}

void tapSessions(int x, int y) {
    if (ota::installing()) return;
    if (sessionsui::startupOpen()) {
        if (task == Task::Idle && ota::updateAvailable() && x >= 1030 && x < 1260 && y >= 8 && y < 44) {
            ota_notes_ui::offer();
            dirty = true;
            return;
        }
        sessionsui::tapStartup(x, y);
        if (sessionsui::takeStartupHome()) {
            sessionsHome();
        }
        dirty = true;
        return;
    }
    if (task == Task::Idle && ota::updateAvailable() && x >= 970 && x < 1256 && y >= 16 && y < 64) {
        ota_notes_ui::offer();
        dirty = true;
        return;
    }
    bool bottom = y >= BUTTON_Y && y < BUTTON_Y + HEIGHT;
    bool center = abs(x - MID) < WIDTH / 2;
    bool left = x >= LEFT && x < LEFT + WIDTH;
    bool right = x >= RIGHT && x < RIGHT + WIDTH;
    if (flow.page == Page::ConfirmCleanup) {
        if (bottom && left) show(Page::Sessions);
        if (bottom && right && !cloud::busy()) {
            flow.page = Page::Sessions;
            cleanIndex = cleaned = failed = 0;
            task = Task::Cleaning;
        }
        return;
    }
    if (showUploadPicker()) {
        bool row1 = y >= 444 && y < 444 + HEIGHT;
        bool row2 = shortCount && y >= 544 && y < 544 + HEIGHT;
        if (row2 && center) {
            sessionsHome();
            return;
        }
        if (row1 && left) {
            if (shortCount) show(Page::ConfirmCleanup);
            else sessionsHome();
            return;
        }
        if (row1 && right) {
            if (!net::connected() && !net::hasStoredNetwork()) {
                checked = false;
                openWifi(Page::Sessions);
            } else if (cloud::uploadPending()) {
                stopping = false;
                task = Task::Uploading;
            } else strcpy(notice, i18n::pick("Couldn't start the upload. Please try again.",
                                             "Kon de upload niet starten. Probeer opnieuw."));
            return;
        }
        for (int i = 0; i < pickerChipCount; ++i) {
            if (!pickerChips[i].hit(x, y)) continue;
            cloud::UploadMeta meta = cloud::uploadMeta();
            if (pickerChips[i].kind == 0) {
                if (meta.teamId != pickerChips[i].id || meta.clubId != pickerChips[i].clubId) {
                    meta = cloud::UploadMeta{};
                    meta.teamId = pickerChips[i].id;
                    meta.clubId = pickerChips[i].clubId;
                    cloud::setUploadMeta(meta);
                }
            } else if (pickerChips[i].kind == 1) {
                meta.boatId = pickerChips[i].id;
                cloud::setUploadMeta(meta);
            } else if (pickerChips[i].kind == 2) {
                int pos = -1;
                for (int k = 0; k < meta.crewCount; ++k)
                    if (meta.crewIds[k] == pickerChips[i].id) pos = k;
                if (pos >= 0) {
                    for (int k = pos; k + 1 < meta.crewCount; ++k) meta.crewIds[k] = meta.crewIds[k + 1];
                    meta.crewCount--;
                } else if (meta.crewCount < cloud::MAX_CREW_SELECT) {
                    meta.crewIds[meta.crewCount++] = pickerChips[i].id;
                }
                cloud::setUploadMeta(meta);
            }
            dirty = true;
            return;
        }
        return;
    }
    if (bottom && center) {
        if (task == Task::Uploading) {
            stopping = true;
            cloud::stopAfterCurrent();
        } else sessionsHome();
        return;
    }
    if (task != Task::Idle || y < ACTION_Y || y >= ACTION_Y + HEIGHT) return;
    bool action = candidates && (!checked || pending);
    if (shortCount && (action ? left : center)) show(Page::ConfirmCleanup);
    else if (action && (shortCount ? right : center)) {
        if (!cloud::isSignedIn()) openWifi(Page::Email);
        else if (!checked || (!net::connected() && !net::hasStoredNetwork())) {
            checked = false;
            if (net::connected() || (net::hasStoredNetwork() && net::state() != net::State::Failed)) {
                notice[0] = '\0';
                task = Task::Connecting;
            } else openWifi(Page::Sessions);
        } else if (cloud::uploadPending()) {
            stopping = false;
            task = Task::Uploading;
        } else strcpy(notice, i18n::pick("Couldn't start the upload. Please try again.",
                                         "Kon de upload niet starten. Probeer opnieuw."));
    }
}

// ---- Strava setup -----------------------------------------------------------
// The cloud worker owns Wi-Fi and the server calls. This page only starts a
// job, shows the QR code the server returns, and watches for the link.

constexpr int STRAVA_SETUP_Y = 330;  // Set up / Check status, above the Remind and Ignore row
constexpr int STRAVA_POLL_MS = 5000;

bool stravaNeedsWifi() { return !net::connected() && !net::hasStoredNetwork(); }

void updateStrava(bool pressed) {
    if (stravaTask != StravaTask::Idle) {
        if (cloud::busy() || pressed) return;
        stravaTask = StravaTask::Idle;
        bool error = false;
        cloud::status(notice, sizeof(notice), error);
        dirty = true;
        if (cloud::stravaInfo().linked) dismiss();
        return;
    }
    const auto info = cloud::stravaInfo();
    if (info.linked) {
        dismiss();
        return;
    }
    // While a QR code is on screen, poll so the page continues as soon as the phone finishes.
    if (info.url[0] && !pressed && !stravaNeedsWifi() && !cloud::busy() &&
        millis() - stravaLastPoll >= STRAVA_POLL_MS) {
        stravaLastPoll = millis();
        if (cloud::stravaAction("status")) {
            stravaTask = StravaTask::Checking;
            dirty = true;
        }
    }
}

void drawStrava() {
    constexpr int center = MID - WIDTH / 2;
    const auto info = cloud::stravaInfo();
    bool qr = info.url[0] != '\0';
    if (!qr && stravaTask != StravaTask::Idle) {
        logo(120, 2);
        label(stravaTask == StravaTask::Starting ? i18n::pick("Starting Strava setup...", "Strava instellen...") : i18n::pick("Checking Strava...", "Strava controleren..."),
              MID, 290, pal.fg, 1160, 44);
        label(i18n::pick("This only takes a moment.", "Dit duurt maar even."), MID, 355, pal.label, 1160, 28);
        return;
    }
    if (qr) {
        // The URL is at most 255 bytes, which fits QR version 10. Keep a white quiet zone on both themes.
        cv->fillRect(40, 44, 340, 340, TFT_WHITE);
        cv->qrcode(info.url, 60, 64, 300, 10);

        int x = 420, y = 56;
        cv->setTextDatum(top_left);
        cv->setFont(&fonts::FreeSansBold18pt7b);
        cv->setTextColor(pal.fg);
        cv->drawString(i18n::pick("Scan to connect Strava", "Scan om Strava te koppelen"), x, y);
        cv->setFont(&fonts::FreeSans12pt7b);
        cv->setTextColor(pal.label);
        y += 62;
        cv->drawString(i18n::pick("1. Scan the QR code with your phone", "1. Scan de QR-code met je telefoon"), x, y);
        y += 44;
        cv->drawString(i18n::pick("2. Sign in to Strava and approve upload access", "2. Log in bij Strava en geef toestemming voor uploads"), x, y);
        y += 44;
        cv->drawString(i18n::pick("3. This screen continues automatically when connected", "3. Na het koppelen ga je automatisch verder"), x, y);
        y += 50;
        cv->setTextColor(notice[0] ? pal.warn : pal.label);
        cv->drawString(notice[0] ? notice : i18n::pick("Waiting for your phone...", "Wachten op je telefoon..."), x, y);

        button(center, i18n::pick("Check status", "Status controleren"), false, STRAVA_SETUP_Y);
        button(LEFT, i18n::pick("Remind me later", "Herinner me later"), false);
        button(RIGHT, i18n::pick("Ignore Strava", "Strava negeren"), false);
        return;
    }

    logo(76, 1);
    label(i18n::pick("Connect Strava", "Strava koppelen"), MID, 152, pal.fg, 1160, 48);
    label(notice[0] ? notice : i18n::pick("Strava is not set up for your account yet.", "Strava is nog niet ingesteld voor je account."), MID, 220,
          notice[0] ? pal.warn : pal.fg, 1160, 30);
    label(i18n::pick("Set up Strava to upload your rowing sessions automatically.", "Stel Strava in om je roeisessies automatisch te uploaden."), MID, 272, pal.label, 1160, 26);
    button(center, stravaNeedsWifi() ? i18n::pick("Connect Wi-Fi", "Verbind Wi-Fi") : i18n::pick("Set up Strava", "Strava instellen"), true, STRAVA_SETUP_Y);
    button(LEFT, i18n::pick("Remind me later", "Herinner me later"), false);
    button(RIGHT, i18n::pick("Ignore Strava", "Strava negeren"), false);
}

void tapStrava(int x, int y) {
    if (stravaTask != StravaTask::Idle) return;
    bool center = abs(x - MID) < WIDTH / 2;
    bool left = x >= LEFT && x < LEFT + WIDTH;
    bool right = x >= RIGHT && x < RIGHT + WIDTH;
    if (y >= BUTTON_Y && y < BUTTON_Y + HEIGHT) {
        if (left) {
            // Asked again on the next startup.
            dismiss();
            return;
        }
        if (right) {
            settings::get().stravaIgnored = true;
            settings::save();
            dismiss();
            return;
        }
    }
    if (!center || y < STRAVA_SETUP_Y || y >= STRAVA_SETUP_Y + HEIGHT) return;
    if (stravaNeedsWifi()) {
        openWifi(Page::Strava);
        return;
    }
    notice[0] = '\0';
    if (cloud::stravaInfo().url[0]) {
        if (cloud::stravaAction("status")) {
            stravaTask = StravaTask::Checking;
            stravaLastPoll = millis();
        } else strcpy(notice, i18n::pick("Couldn't check Strava. Please try again.", "Strava controleren mislukt. Probeer het opnieuw."));
    } else if (cloud::stravaAction("start")) {
        stravaTask = StravaTask::Starting;
        stravaLastPoll = millis();
    } else strcpy(notice, i18n::pick("Couldn't start Strava setup. Please try again.", "Strava instellen mislukt. Probeer het opnieuw."));
}

}  // namespace

void splash(M5Canvas& canvas, const Palette& colors) {
    cv = &canvas;
    pal = colors;
    pal.accent = pal.bg == TFT_BLACK ? AQUA : NAVY;
    M5.Display.fillScreen(pal.bg);
    cv->fillSprite(pal.bg);
    logo(212, 3);
    label("OpenRowCoach", MID, 392, pal.fg, 1100, 62);
    char version[48];
    snprintf(version, sizeof(version), i18n::pick("Version %s", "Versie %s"), ota::currentVersion());
    label(version, MID, 470, pal.label, 1000, 30);
    fb::push(*cv, 0, Y);
    flow.since = millis();
}

bool homeRequested() { return flow.homeRequested; }
bool active() { return flow.page != Page::Done; }
bool wifi() { return flow.page == Page::Wifi; }
void dismiss() {
    if (flow.waiting || task == Task::Cleaning || task == Task::Uploading || stravaTask != StravaTask::Idle ||
        ota::installing() || cloud::busy() || sessionsui::startupCleaning())
        return;
    if (flow.page == Page::Oars && !oarsetup::leave()) return;
    if (flow.page == Page::Updates) {
        if (oarcontrolui::locked() || ota_notes_ui::visible()) return;
        if (oarcontrolui::visible()) oarcontrolui::close();
        if (queriedSticks && oarctl::busy()) oarctl::cancel();
    }
    if (wifi()) net::watchScan(false);
    sessionsui::leaveStartup();
    if (task == Task::Checking) cloud::cancelCheck();
    if (wifi() || net::state() != net::State::Off || net::transferring()) net::disconnect();
    flow.page = Page::Done;
}

void update(bool pressed) {
    uint32_t now = millis();
    if (flow.page == Page::Splash && now - flow.since >= 1200) {
        recordings::scan();
        countSessions();
        cloud::ownerName(owner, sizeof(owner));
        cloud::email(email, sizeof(email));
        flow.begin(millis(), cloud::isSignedIn(), owner[0]);
        netAtBoot = net::hasStoredNetwork();
        checkFirmware = netAtBoot;
        show(flow.page);
    } else if (wifi() && net::connected() && !pressed) {
        flow.connected();
        show(flow.page);
    } else if (flow.waiting && !cloud::busy()) {
        bool error;
        cloud::status(notice, sizeof(notice), error);
        bool signedIn = cloud::isSignedIn();
        if (signedIn) cloud::ownerName(owner, sizeof(owner));
        flow.completed(!error, signedIn, owner[0]);
        if (error) {
            if (flow.page == Page::Code) osk::start("", 6, osk::Kind::Code);
            dirty = true;
        } else {
            if (!signedIn) sentAt = now;
            show(flow.page);
        }
    } else if (flow.page == Page::Welcome) {
        if (pressed) flow.interacted = true;
        bool online = hr::get().state == hr::State::Connected;
        if (flow.autoStart(settings::get().modeChosen, hr::pairing()) && !flow.secondsLeft(now) && !ota::installing() &&
            !ota_notes_ui::visible())
            continueWelcome(true);
        if (online) confirmPair = false;
    } else if (flow.page == Page::Oars) {
        if (oarsetup::update(pressed)) continueWelcome();
    } else if (flow.page == Page::Updates) {
        if (flow.advanceUpdates(now, pressed) && !ota::installing() &&
            !ota_notes_ui::visible() && !oarcontrolui::visible()) continueUpdates();
        else if (flow.review != Review::None) {
            if (!checkFirmware && !ota::busy() && !oarcache::view().busy && !oarctl::busy() && !net::transferring()) {
                if (flow.review == Review::Sensors) oarcontrolui::openUpdates();
                else if (ota::updateAvailable()) ota_notes_ui::offer();
                else {
                    bool error = false;
                    ota::status(notice, sizeof(notice), error);
                    if (!notice[0]) strcpy(notice, i18n::pick("No tablet update found.", "Geen tabletupdate gevonden."));
                }
                flow.review = Review::None;
                dirty = true;
            }
        } else checkSticks();
    } else if (flow.page == Page::Sessions) {
        updateSessions(pressed);
        // Cleanup used to advance only when the startup screen redrew. After the
        // confirm tap the screen stopped refreshing, so progress froze until another tap.
        if (sessionsui::startupCleaning()) {
            sessionsui::stepStartupCleanup();
            dirty = true;
        }
    }
    else if (flow.page == Page::Strava) updateStrava(pressed);
    // The asynchronous SD cache scan can outlast the splash. Don't lose
    // the boot check or interrupt the user if they have started pairing.
    if (checkFirmware && !oarcache::view().busy && !oarctl::busy() && !hr::pairing() && !cloud::busy() &&
        (flow.page == Page::Welcome || flow.page == Page::Intro || flow.page == Page::Updates)) {
        checkFirmware = false;
        ota::check();
    }
}

void draw(bool feedbackChanged) {
    if (flow.page == Page::Splash || wifi() || !active()) return;
    static bool resendShown = false;
    static uint32_t lastWelcome = 0;
    if (flow.page == Page::Code && resendShown != canResend()) dirty = true;
    bool refresh = flow.page == Page::Welcome || flow.page == Page::Oars || flow.page == Page::Updates || task == Task::Checking ||
                   task == Task::Uploading || task == Task::Cleaning || stravaTask != StravaTask::Idle ||
                   ota::busy() || (sessionsui::startupOpen() &&
                                   (cloud::busy() || sessionsui::startupScrollable() || sessionsui::startupCleaning()));
    if (refresh && millis() - lastWelcome >= 500) dirty = true;
    if (!dirty && !feedbackChanged) return;
    // The keyboard owns the lower part of this canvas. Reuse the existing
    // header on press/release frames unless it contains a live Resend button.
    if (!dirty && !flow.waiting && (flow.page == Page::Email || flow.page == Page::Name ||
                                    (flow.page == Page::Code && !resendShown))) {
        drawKeys();
        fb::push(*cv, 0, Y);
        return;
    }
    if (flow.page == Page::Code) resendShown = canResend();
    if (refresh) lastWelcome = millis();
    dirty = false;
    cv->fillSprite(pal.bg);
    if (ota_notes_ui::visible() && !ota::installing()) {
        ota_notes_ui::draw(*cv, pal);
        fb::push(*cv, 0, Y);
        return;
    }
    if (flow.page == Page::Intro) {
        logo(98, 2);
        label(i18n::pick("Welcome to OpenRowCoach", "Welkom bij OpenRowCoach"), MID, 239, pal.fg, 1180, 54);
        label(i18n::pick("Connect to Wi-Fi to sign up or sign in with your email.",
                         "Verbind met Wi-Fi om je aan te melden of in te loggen met je e-mail."),
              MID, 320, pal.label, 1160, 30);
        label(i18n::pick("New here? Your first sign-in creates your account.",
                         "Nieuw hier? Je eerste login maakt je account aan."),
              MID, 367, pal.label, 1160, 26);
        button(LEFT, i18n::pick("Row offline", "Offline roeien"), false);
        button(RIGHT, i18n::pick("Sign up or sign in", "Aanmelden of inloggen"), true);
    } else if (flow.page == Page::Welcome) drawWelcome();
    else if (flow.page == Page::Updates) drawUpdates();
    else if (flow.page == Page::Oars) oarsetup::draw(*cv, pal);
    else if (flow.page == Page::Sessions || flow.page == Page::ConfirmCleanup) drawSessions();
    else if (flow.page == Page::Strava) drawStrava();
    else drawEditor();
    // The shared upload and cleanup pages draw on the Sessions canvas.
    if (!sessionsui::startupOpen()) fb::push(*cv, 0, Y);
    static bool loggedSessions = false;
    if (!loggedSessions && flow.page == Page::Sessions) {
        loggedSessions = true;
        Serial.printf("[startup] %s: sessions drawn, stackMin=%u\n",
                      settings::get().advanced ? "Advanced" : "Standard",
                      (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    }
}

bool pressNavigation(int x, int y) {
    if (flow.waiting || ota_notes_ui::visible() || ota::installing()) return false;
    if (flow.page == Page::Updates && !oarcontrolui::visible()) {
        const int button = updateButtonAt(x, y);
        if (button < 0) return false;
        dirty = true;
        if (button == 2) continueUpdates();
        else if (button == 1) flow.requestReview(Review::Sensors);
        else {
            flow.requestReview(Review::Tablet);
            if (queriedSticks && oarctl::busy() && !oarctl::installing()) oarctl::cancel();
            if (!ota::busy() && !ota::updateAvailable()) checkFirmware = true;
        }
        return true;
    }
    if (flow.page != Page::Welcome) return false;
    const auto choice = modeAt(x, y);
    if (choice == ModeChoice::None) return false;
    const bool advanced = choice == ModeChoice::Advanced;
    auto& s = settings::get();
    if (!s.modeChosen || s.advanced != advanced) {
        s.advanced = advanced;
        s.modeChosen = true;
        settings::save();
    }
    continueWelcome();
    return true;
}

void tap(int x, int y) {
    if (flow.waiting || flow.page == Page::Splash || ota::installing()) return;
    dirty = true;
    if (ota_notes_ui::visible()) {
        auto action = ota_notes_ui::tap(x, y);
        if (action == ota_notes_ui::Action::Install) ota::install();
        return;
    }
    if (flow.page == Page::Updates) {
        if (oarcontrolui::visible()) {
            if (x >= 996 && x < 1256 && y >= 8 && y < 72) oarcontrolui::back();
            else oarcontrolui::tap(x, y, oars::view());
            return;
        }
        // Tapping the notes pauses the countdown for reading.
        if (y >= 160 && y < 370) flow.interacted = true;
        pressNavigation(x, y);
        return;
    }
    if (flow.page == Page::Oars) {
        if (oarsetup::tap(x, y)) continueWelcome();
        return;
    }
    if (flow.page == Page::Welcome && !ota::installing() && ota::updateAvailable() && x >= UPDATE_X &&
        x < UPDATE_X + UPDATE_W && y >= UPDATE_Y && y < UPDATE_Y + UPDATE_H) {
        installTapped = true;
        ota_notes_ui::offer();  // show what changed before installing
        return;
    }
    if (wifi()) {
        net::disconnect();
        show(flow.resume == Page::Sessions ? Page::Sessions :
             flow.resume == Page::Strava ? Page::Strava : Page::Intro);
        return;
    }
    if (flow.page == Page::Sessions || flow.page == Page::ConfirmCleanup) {
        tapSessions(x, y);
        return;
    }
    if (flow.page == Page::Strava) {
        tapStrava(x, y);
        return;
    }
    if (flow.page == Page::Intro) {
        if (y < BUTTON_Y || y >= BUTTON_Y + HEIGHT) return;
        if (x >= RIGHT && x < RIGHT + WIDTH) openWifi(Page::Email);
        if (x >= LEFT && x < LEFT + WIDTH) show(Page::Welcome);
        return;
    }
    if (flow.page == Page::Welcome) {
        flow.interacted = true;
        if (pressNavigation(x, y)) return;
        if (y < SENSOR_Y || y >= SENSOR_Y + HEIGHT || hr::pairing() || hr::wifiPaused() ||
            hr::get().state == hr::State::Connected) return;
        int pairX = confirmPair ? LEFT : MID - WIDTH / 2;
        if (confirmPair && x >= RIGHT && x < RIGHT + WIDTH) confirmPair = false;
        else if (x >= pairX && x < pairX + WIDTH) {
            if (hr::hasSaved() && !confirmPair) confirmPair = true;
            else {
                confirmPair = false;
                triedPair = true;
                hr::startPairing();
            }
        }
        return;
    }
    if (flow.page == Page::Code && canResend() && x >= 1010 && x < 1240 && y >= 0 && y < 64) {
        osk::start("", 6, osk::Kind::Code);
        submit(false);
        return;
    }
    size_t previousLength = strlen(osk::text());
    osk::Result result = osk::tap(x, y, cv->width(), KEYS);
    if (strlen(osk::text()) != previousLength) notice[0] = '\0';
    if (result == osk::Result::Cancel) {
        if (flow.page == Page::Name) show(Page::Welcome);
        else if (flow.page == Page::Code) show(Page::Email);
        else {
            net::disconnect();
            show(Page::Intro);
        }
    } else if (result == osk::Result::Save) {
        if (flow.page == Page::Email) {
            strlcpy(email, osk::text(), sizeof(email));
            if (!validEmail(email)) strcpy(notice, i18n::pick("Enter an email like alex@example.com.",
                                                              "Voer een e-mail in zoals alex@example.com."));
            else submit(false);
        } else if (flow.page == Page::Code) {
            if (strlen(osk::text()) != 6) strcpy(notice, i18n::pick("Enter all six digits from your email.",
                                                                    "Voer alle zes cijfers uit je e-mail in."));
            else submit(true);
        } else if (flow.page == Page::Name) {
            if (!osk::text()[0]) strcpy(notice, i18n::pick("Enter your name or tap Back to skip.",
                                                           "Voer je naam in of tik Terug om over te slaan."));
            else if (!cloud::setOwnerName(osk::text())) strcpy(notice, i18n::pick("Couldn't save your name. Please try again.",
                                                                                  "Kon je naam niet opslaan. Probeer opnieuw."));
            else {
                cloud::ownerName(owner, sizeof(owner));
                show(Page::Welcome);
            }
        }
    }
}

bool scrollable() { return sessionsui::startupScrollable(); }

void dragStart(int x, int y) { sessionsui::dragStartupStart(x, y); }
void dragMove(int x, int y) { sessionsui::dragStartupMove(x, y); }
void dragEnd(int x, int y) { sessionsui::dragStartupEnd(x, y); }

}  // namespace startup
