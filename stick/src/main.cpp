// Oar sensor for the M5Stack StickS3. See ../README.md ("Oar sensors") and oar_tracker.h.
//
// Fasten the stick to the oar, anywhere and in any direction, with its screen where the rower can see
// it. After a dozen or so strokes it finds square to the boat itself; holding the front button for two
// seconds with the oar square sets the angle to zero by hand instead.
// The stick tells OpenRowCoach the angle of the oar and, for every stroke, when its catch and finish were,
// by Bluetooth advertisements. Only management needs a temporary connection.

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <esp_mac.h>
#include <esp_timer.h>

#include <algorithm>

#include "oar_battery.h"
#include "oar_menu.h"
#include "oar_protocol.h"
#include "oar_server.h"
#include "oar_tracker.h"
#ifdef OAR_CALIBRATION
#include "oar_calibration.h"
#endif

#ifndef FW_BUILD
#define FW_BUILD "unknown build"  // set by version.py: git commit and build date
#endif

namespace {

constexpr uint32_t IMU_PERIOD_US = 10000;  // 100 Hz
constexpr uint32_t DRAW_PERIOD_MS = 100;
constexpr uint32_t ZERO_HOLD_MS = 2000;
// The screen is the biggest consumer after the radio, so it sleeps when nobody is looking: it is on for a
// minute after the start and for 30 s after every button press. OpenRowCoach shows the battery of every stick.
constexpr uint32_t BOOT_SCREEN_MS = 60000;
constexpr uint32_t SCREEN_ON_MS = 30000;
constexpr uint8_t SCREEN_BRIGHTNESS = 80;

oartrack::Tracker tracker;
oarmenu::Menu menu;
oarmenu::BroadcastClock broadcast;
Preferences settings;
uint8_t broadcastHz = oarmenu::rates[0];
const char* menuError = nullptr;
M5Canvas canvas(&M5.Display);
bool screenOn = true;
uint32_t screenUntil = 0;
bool controlReady = false, advertised = false;
#ifndef OAR_CALIBRATION
unsigned goodSamples = 0;
uint32_t bootTestStart = 0;
#endif
bool codeDrawn = false;

void setScreen(bool on) {
    if (on == screenOn) return;
    screenOn = on;
    if (on) {
        M5.Display.wakeup();
        M5.Display.setBrightness(SCREEN_BRIGHTNESS);
    } else {
        menu.close();
        M5.Display.setBrightness(0);
        M5.Display.sleep();
    }
}

void wakeScreen(uint32_t now) {
    screenUntil = now + SCREEN_ON_MS;
    setScreen(true);
}

uint16_t stickId = 0;
uint8_t seq = 0;
uint8_t batteryPct = 255;
uint32_t zeroFlashMs = 0;
bool zeroDone = false;  // the long press of this hold has already been used
int page = 0;           // B cycles angle, large ID, battery

bool recordingCalibration() {
#ifdef OAR_CALIBRATION
    return oarcal::active();
#else
    return false;
#endif
}

oarmenu::Menu::Action calibrationAction() {
#ifdef OAR_CALIBRATION
    if (oarcal::active()) return oarmenu::Menu::StopCal;
    if (oarcal::state == oarcal::READY) return oarmenu::Menu::StartCal;
    if (oarcal::hasRecording()) return oarmenu::Menu::DeleteCal;
#endif
    return oarmenu::Menu::None;
}

inline uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }
inline double nowS() { return esp_timer_get_time() * 1e-6; }

// The id comes from the factory MAC, so it is the same after every restart, and is shown on the screen.
uint16_t makeId() {
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    uint32_t h = 2166136261u;  // FNV-1a
    for (int i = 0; i < 6; i++) h = (h ^ mac[i]) * 16777619u;
    uint16_t id = (uint16_t)((h >> 16) ^ h);
    return id ? id : 1;
}

uint16_t agoMs(uint32_t ms, double t) {
    uint32_t at = (uint32_t)llround(t * 1000.0);
    uint32_t d = ms - at;
    return d >= 0xFFFF ? oarproto::AGO_NONE : (uint16_t)d;
}

int16_t deci(float deg) {
    float v = deg * 10.0f;
    if (v > 32000) v = 32000;
    if (v < -32000) v = -32000;
    return (int16_t)lroundf(v);
}

int16_t deciOrNone(float deg) { return isnan(deg) ? oarproto::NONE16 : deci(deg); }

int16_t msOrNone(float s) {
    if (isnan(s)) return oarproto::NONE16;
    float v = s * 1000.0f;
    return (int16_t)lroundf(v > 32000 ? 32000 : (v < -32000 ? -32000 : v));
}

int8_t halfOrNone(float deg) {
    if (isnan(deg)) return oarproto::NONE8;
    float v = deg * 2.0f;
    return (int8_t)lroundf(v > 127 ? 127 : (v < -127 ? -127 : v));
}

NimBLEAdvertising* adv = nullptr;

bool changeRate(uint8_t hz) {
    if (!adv) return false;
    if (hz == broadcastHz) return true;
    // Changing the interval only takes effect on the next advertising start.
    if (adv->isAdvertising() && !adv->stop()) return false;
    adv->setAdvertisingInterval(oarmenu::interval(hz));
    if (!oarserver::busy() && !adv->start()) {
        adv->setAdvertisingInterval(oarmenu::interval(broadcastHz));
        adv->start();
        return false;
    }
    broadcastHz = hz;
    Serial.printf("[oar] broadcast target %u Hz\n", hz);
    return true;
}

const char* applyRate(uint8_t hz) {
    if (!changeRate(hz)) return "Radio error - rate unchanged";
    if (settings.getUChar("hz", 0) != hz && !settings.putUChar("hz", hz)) return "Rate active but not saved";
    return nullptr;
}

#ifdef OAR_CALIBRATION
oarcmd::RecorderHistory history;

const char* setRecorder(bool start) {
    if (start == oarcal::active()) {
        return start || oarcal::hasRecording() ? nullptr : "Not recording";
    }
    if (start && oarcal::state != oarcal::READY) return "Recorder not ready";
    oarcal::toggle(M5.Imu.getType(), FW_BUILD);
    return oarcal::state == oarcal::ERROR_FLASH ? "Save failed - check USB" : nullptr;
}
#endif

void handleCommand(const oarwire::Request& q, oarwire::Reply& r) {
    using oarwire::Action;
    r = {};
    r.id = stickId;
    r.hardware = ESP.getEfuseMac();
    r.token = q.token;
    r.battery = batteryPct;
    r.ota = oarupdate::available();
#ifdef OAR_CALIBRATION
    r.calibration = true;
#endif
    const char* error = oarcmd::check(q, stickId, r.calibration, recordingCalibration(), r.ota, batteryPct);
    if (!error && q.action == Action::Rate) error = applyRate(q.hz);
#ifdef OAR_CALIBRATION
    if (!error && (q.action == Action::Start || q.action == Action::Stop) && !history.seen(q)) {
        error = setRecorder(q.action == Action::Start);
        if (!error) history.remember(q);
    }
    snprintf(r.recorder, sizeof(r.recorder), "%s", oarcal::status());
#endif
    r.hz = broadcastHz;
    snprintf(r.version, sizeof(r.version), "%s", FW_VERSION);
    if (error) snprintf(r.error, sizeof(r.error), "%s", error);
}

void bleBegin() {
    if (!NimBLEDevice::init("OAR")) return;
    NimBLEDevice::setPower(9);  // dBm: the stick may be a few metres from OpenRowCoach, with a rower in between
    adv = NimBLEDevice::getAdvertising();
    if (!adv) return;
    adv->enableScanResponse(false);
    if (settings.begin("oar-radio", false)) {
        broadcastHz = oarmenu::rates[oarmenu::rateIndex(settings.getUChar("hz", broadcastHz))];
        controlReady = oarserver::begin(settings);
    }
    adv->setConnectableMode(controlReady ? BLE_GAP_CONN_MODE_UND : BLE_GAP_CONN_MODE_NON);
    adv->setAdvertisingInterval(oarmenu::interval(broadcastHz));
    Serial.printf("[oar] broadcast target %u Hz\n", broadcastHz);
}

template <typename Packet>
void advertise(const Packet& p) {
    uint8_t buf[2 + sizeof(Packet)];
    buf[0] = oarproto::COMPANY_ID & 0xFF;
    buf[1] = oarproto::COMPANY_ID >> 8;
    memcpy(buf + 2, &p, sizeof(p));
    NimBLEAdvertisementData data;
    data.setFlags(0x06);  // general discoverable, no classic Bluetooth
    data.setManufacturerData(buf, sizeof(buf));
    if (!adv->setAdvertisementData(data) || oarserver::busy()) return;
    if (adv->isAdvertising() || adv->start()) advertised = true;
}

#ifdef OAR_CALIBRATION
oarproto::Diagnostic diagnostic{};
bool sendGyro = false;

void diagnosticSample(uint64_t us, const float* a, const float* w) {
    // Start on two consecutive rowing strokes, not on power-up or static
    // checks. Button B remains available to capture the whole procedure.
    static uint32_t seen = 0;
    static bool previous = false;
    if (seen != tracker.strokeCount()) {
        seen = tracker.strokeCount();
        const auto& s = tracker.last();
        bool rowing = oarcal::state == oarcal::READY && s.catchDeg - s.finishDeg >= oartrack::REAL_ARC_DEG &&
                      s.featherDeg >= oartrack::REAL_FEATHER_DEG && s.recoveryS > 0 && !oarbat::usb();
        if (rowing && previous) {
            oarserver::LocalAction guard;
            if (guard.held) setRecorder(true);
        }
        previous = rowing;
    }
    const float* up = tracker.upVector();
    if (!up) return;
    const float* shaft = tracker.shaftVector();
    int phase = tracker.phaseDirection();
    diagnostic.magic = oarproto::MAGIC;
    diagnostic.version = oarproto::DIAGNOSTIC;
    diagnostic.id = stickId;
    diagnostic.ms = us / 1000;
    diagnostic.flags = (sendGyro ? oarproto::DIAG_GYRO : 0) | (shaft ? oarproto::DIAG_AXIS : 0) |
                       (oarcal::active() ? oarproto::DIAG_REC : 0) |
                       (tracker.still() ? oarproto::DIAG_STILL : phase > 0 ? oarproto::DIAG_DRIVE :
                        phase < 0 ? oarproto::DIAG_RECOVERY : 0);
    for (int i = 0; i < 3; ++i) {
        diagnostic.up[i] = oarcal::quantize(up[i] * 16384);
        diagnostic.shaft[i] = shaft ? (int8_t)lroundf(shaft[i] * 127) : 0;
        diagnostic.raw[i] = oarcal::quantize(sendGyro ? w[i] * 16 : a[i] * 2048);
    }
}
#endif

void buildAndAdvertise(bool buttonDown) {
#ifdef OAR_CALIBRATION
    static int normalPages = 0;
    if (normalPages >= 3 && diagnostic.id && nowMs() - diagnostic.ms < 100) {
        advertise(diagnostic);
        sendGyro = !sendGyro;
        normalPages = 0;
        return;  // do not advance the v2 page counter
    }
    ++normalPages;
#endif
    oarproto::Packet2 p{};
    uint32_t ms = nowMs();
    p.magic = oarproto::MAGIC;
    p.version = oarproto::VERSION_2;
    p.id = stickId;
    p.seq = seq++;
    p.ms = ms;
    p.battery = batteryPct;
    p.angleDeci = deci(tracker.angleDeg());
    float feather = tracker.featherNowDeg(), tilt = tracker.tiltNowDeg();
    p.featherDeci = deciOrNone(feather);
    p.tiltDeci = deciOrNone(tilt);
    p.flags = (controlReady ? oarproto::FLAG_CONTROL : 0) |
              (buttonDown ? oarproto::FLAG_BUTTON : 0) | (tracker.zeroed() ? oarproto::FLAG_ZEROED : 0) |
              (tracker.autoZeroed() ? oarproto::FLAG_AUTO_ZERO : 0) |
              (!isnan(feather) || !isnan(tilt) ? oarproto::FLAG_BLADE : 0);
    if (tracker.strokeCount() > 0) {
        const oartrack::Stroke& s = tracker.last();
        p.flags |= oarproto::FLAG_STROKE;
        p.strokeNo = s.no;
        switch (p.seq % oarproto::PAGES) {
            case oarproto::PAGE_TIMES: {
                p.times.catchAgoMs = agoMs(ms, s.catchT);
                p.times.finishAgoMs = agoMs(ms, s.finishT);
                float rec = s.recoveryS * 1000.0f;
                p.times.recoveryMs = rec > 0 && rec < 65000 ? (uint16_t)rec : 0;
                break;
            }
            case oarproto::PAGE_ANGLES:
                p.angles.catchDeci = deci(s.catchDeg);
                p.angles.finishDeci = deci(s.finishDeg);
                p.angles.featherDeci = deciOrNone(s.featherDeg);
                break;
            default:
                p.blade.squareMs = msOrNone(s.squareS);
                p.blade.featherMs = msOrNone(s.featherS);
                p.blade.driveTiltHalf = halfOrNone(s.driveTiltDeg);
                p.blade.recoveryTiltHalf = halfOrNone(s.recoveryTiltDeg);
                break;
        }
    }
    advertise(p);
}

void readImu() {
    static uint32_t lastUs = 0;
    uint32_t us = (uint32_t)esp_timer_get_time();
    if ((uint32_t)(us - lastUs) < IMU_PERIOD_US) return;
    lastUs = us;
    if (!M5.Imu.update()) return;
    float a[3], w[3];
    M5.Imu.getAccel(&a[0], &a[1], &a[2]);
    M5.Imu.getGyro(&w[0], &w[1], &w[2]);
#ifndef OAR_CALIBRATION
    if (goodSamples < 10 && isfinite(a[0] + a[1] + a[2] + w[0] + w[1] + w[2]) &&
        fabsf(a[0]) + fabsf(a[1]) + fabsf(a[2]) > 0.1f) ++goodSamples;
#endif
    const uint64_t sampleUs = esp_timer_get_time();
    tracker.update(sampleUs * 1e-6, a, w);
#ifdef OAR_CALIBRATION
    if (oarcal::active()) {
        oarcal::sample(sampleUs, a, w, deci(tracker.angleDeg()), deciOrNone(tracker.featherNowDeg()),
                       deciOrNone(tracker.tiltNowDeg()), tracker.strokeCount());
    }
    diagnosticSample(sampleUs, a, w);
#endif
}

#ifdef OAR_CALIBRATION
void drawEraseProgress(unsigned percent) {
    char text[32];
    snprintf(text, sizeof(text), "Deleting... %u%%", percent);
    canvas.fillSprite(TFT_BLACK);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(TFT_ORANGE, TFT_BLACK);
    canvas.drawString(text, canvas.width() / 2, 49);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString("Keep power on", canvas.width() / 2, 89);
    canvas.pushSprite(0, 0);
}
#endif

void menuItem(int x, int y, int w, uint8_t index, const char* label) {
    bool selected = menu.selected == index;
    bool warn = index == oarmenu::Menu::Power || index == oarmenu::Menu::Unlink ||
                (index == oarmenu::Menu::Calibration && calibrationAction() == oarmenu::Menu::DeleteCal);
    uint16_t bg = selected ? (warn ? TFT_ORANGE : TFT_CYAN) : 0x18E3;
    canvas.fillRoundRect(x, y, w, 36, 5, bg);
    canvas.setTextColor(selected ? TFT_BLACK : TFT_WHITE, bg);
    canvas.drawString(label, x + w / 2, y + 18);
}

void drawMenu(const char* id) {
    using Menu = oarmenu::Menu;
    const int W = canvas.width(), H = canvas.height();
    char title[32];
    canvas.setTextDatum(middle_center);
    canvas.setTextSize(1);
    canvas.setFont(&fonts::Font2);
    if (menu.confirming) {
        bool deleting = menu.selected == Menu::Calibration;
        bool unlink = menu.selected == Menu::Unlink;
        if (deleting) snprintf(title, sizeof(title), "Delete log %s?", id);
        canvas.setFont(&fonts::Font4);
        canvas.setTextColor(TFT_ORANGE, TFT_BLACK);
        canvas.drawString(deleting ? title : unlink ? "Unlink Tab5?" : "Power off?", W / 2, 37);
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(TFT_WHITE, TFT_BLACK);
        canvas.drawString(deleting ? "Permanent. Back up first." : unlink ? "Forget the trusted Tab5" :
                          recordingCalibration() ? "Stop recording first" : "Stop broadcasting", W / 2, 72);
        canvas.drawString(deleting ? "A: Cancel     2x A: Delete" : unlink ? "A: Cancel     2x A: Unlink" :
                          "A: Cancel     2x A: Power off", W / 2, H - 17);
        return;
    }
    const char* link = !controlReady ? "BLE error" : oarserver::linked ? "Linked" : "No Tab";
#ifdef OAR_CALIBRATION
    snprintf(title, sizeof(title), "%s  %s  %s  %u Hz", id, oarcal::status(), link, broadcastHz);
#else
    snprintf(title, sizeof(title), "%s    %s    %u Hz", id, link, broadcastHz);
#endif
    canvas.setTextColor(menuError ? TFT_ORANGE : TFT_WHITE, TFT_BLACK);
    canvas.drawString(menuError ? menuError : title, W / 2, 13);
    canvas.setFont(&fonts::Font4);
    int w = (W - 16) / 3;
    for (uint8_t i = 0; i < oarmenu::rateCount; ++i) {
        char label[8];
        snprintf(label, sizeof(label), "%u Hz", oarmenu::rates[i]);
        menuItem(4 + i * (w + 4), 28, w, i, label);
    }
    auto cal = calibrationAction();
    if (oarserver::linked) {
        canvas.setFont(&fonts::Font2);
        bool hasCal = cal != Menu::None;
        if (hasCal) menuItem(4, 69, 60, Menu::Calibration,
                             cal == Menu::StartCal ? "Start" : cal == Menu::StopCal ? "Stop" : "Delete");
        menuItem(hasCal ? 68 : 4, 69, hasCal ? 46 : 92, Menu::Power, hasCal ? "Off" : "Power off");
        menuItem(hasCal ? 118 : 100, 69, hasCal ? 60 : 78, Menu::Unlink, "Unlink");
        menuItem(182, 69, W - 186, Menu::Back, "Back");
    } else if (cal != Menu::None) {
        canvas.setFont(&fonts::Font2);
        const char* label = cal == Menu::StartCal ? "Start CAL" : cal == Menu::StopCal ? "Stop CAL" : "Delete CAL";
        menuItem(4, 69, 89, Menu::Calibration, label);
        menuItem(97, 69, 81, Menu::Power, "Power off");
        menuItem(182, 69, W - 186, Menu::Back, "Back");
    } else {
        menuItem(4, 69, 134, Menu::Power, "Power off");
        menuItem(142, 69, W - 146, Menu::Back, "Back");
    }
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString("A: Next       2x A: Select", W / 2, H - 14);
}

void drawControl(const char* id) {
    using namespace oarserver;
    int x = canvas.width() / 2;
    char line[40];
    bool comparing = phase == Compare && !cancelled;
    int progress = percent;
    canvas.setTextDatum(middle_center);
    canvas.setTextSize(1);
    canvas.setFont(&fonts::Font2);
    snprintf(line, sizeof(line), "OAR %s    %s", id, comparing ? "Compare with Tab5" :
             progress >= 0 ? "Firmware update" : linked ? "Tab5 linked" : "Tab5 connection");
    canvas.drawString(line, x, 16);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    if (comparing) snprintf(line, sizeof(line), "%06lu", (unsigned long)pin);
    else if (progress >= 0) snprintf(line, sizeof(line), "%d%%", progress);
    else snprintf(line, sizeof(line), "%s", cancelled ? "Closing" : phase == Approved ?
                  "Confirm on Tab5" : recordingCalibration() ? "Recording" : "Connected");
    canvas.drawString(line, x, 61);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString(comparing ? "A: Codes match    B: Cancel" :
                      progress == 100 ? "Restarting" : "B: Cancel", x, 113);
    canvas.pushSprite(0, 0);
    codeDrawn = comparing;
}

void drawBattery(const char* idText) {
    // M5PM1 PWR_CFG: CHG_EN bit 0, BOOST_EN bit 3. Read back the
    // actual settings, including any changes since M5.begin().
    uint8_t cfg = 0, vin[2] = {};
    bool configOk = M5.In_I2C.readRegister(0x6E, 0x06, &cfg, 1, 100000);
    bool vinOk = M5.In_I2C.readRegister(0x6E, 0x24, vin, 2, 100000);
    int vbus = vin[0] | (vin[1] << 8);
    auto state = M5.Power.getChargeState();
    bool charging = state == m5::charge_state_t::charging;
    const char* status = charging ? "Charging" :
                         state != m5::charge_state_t::not_charging ? "Status unknown" :
                         !vinOk ? "USB unknown" : vbus < 4000 ? "On battery" : "USB idle";

    int w = canvas.width();
    char line[48];
    canvas.setTextSize(1);
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(top_left);
    canvas.drawString(idText, 4, 1);
    canvas.setTextDatum(top_right);
    if (oarbat::valid()) snprintf(line, sizeof(line), "%d mV   %u%%", oarbat::millivolts(), batteryPct);
    else snprintf(line, sizeof(line), "Cell unknown");
    canvas.drawString(line, w - 4, 1);
    canvas.setTextDatum(top_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(charging ? TFT_GREEN : TFT_ORANGE, TFT_BLACK);
    canvas.drawString(status, w / 2, 19);

    const auto& trend = oarbat::trend();
    int ma = 0;
    bool ready = oarbat::valid() && vinOk && (vbus >= 4000) == trend.usb;
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    if (ready && trend.estimate(ma)) {
        snprintf(line, sizeof(line), "Est. %+d mA", ma);
        canvas.setTextColor(ma < 0 ? TFT_ORANGE : TFT_CYAN, TFT_BLACK);
    } else snprintf(line, sizeof(line), "Est. -- mA");
    canvas.drawString(line, w / 2, 45);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    if (ready && trend.seconds())
        snprintf(line, sizeof(line), "Cell %+d mV in %u:%02u", trend.deltaMv(),
                 (unsigned)trend.seconds() / 60, (unsigned)trend.seconds() % 60);
    else snprintf(line, sizeof(line), "Waiting for cell trend");
    canvas.drawString(line, w / 2, 73);
    if (vinOk && vbus >= 4000 && oarbat::usbMinimum())
        snprintf(line, sizeof(line), "USB %d mV   min %d", vbus, oarbat::usbMinimum());
    else if (vinOk) snprintf(line, sizeof(line), "USB %d mV", vbus);
    else snprintf(line, sizeof(line), "USB read error");
    canvas.drawString(line, w / 2, 88);
    snprintf(line, sizeof(line), "Charger %s    Boost %s", !configOk ? "?" : cfg & 1 ? "ON" : "OFF",
             !configOk ? "?" : cfg & 8 ? "ON" : "OFF");
    canvas.drawString(line, w / 2, 103);
    canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString("B: angle     2x A: menu", w / 2, 119);
    canvas.pushSprite(0, 0);
}

void draw(bool buttonDown) {
    const int W = canvas.width(), H = canvas.height();
    char idText[5];
    oarproto::idText(stickId, idText);
    canvas.fillSprite(TFT_BLACK);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);

    if (oarserver::busy()) return drawControl(idText);
    if (menu.open) {
        drawMenu(idText);
        canvas.pushSprite(0, 0);
        return;
    }

    if (page == 2) return drawBattery(idText);
    if (page == 1) {
        canvas.setTextDatum(middle_center);
        canvas.setTextSize(1);
        canvas.setFont(&fonts::Font2);
        char title[48];
        snprintf(title, sizeof(title), "%s   %u Hz   %s", FW_VERSION, broadcastHz,
                 oarserver::linked ? "Tab5 linked" : "No Tab5");
        canvas.drawString(title, W / 2, 18);
        // DejaVu72, not Font8: Font8 is a numbers-only font (digits, ':', '-' and '.'; every other
        // character is drawn as a space), so a hex id such as 4BE3 lost its letters and read "4 3".
        // DejaVu72 is about as large and has the whole ASCII set; four characters fit the 240 px width.
        canvas.setFont(&fonts::DejaVu72);
        canvas.drawString(idText, W / 2, H / 2 + 12);
        canvas.setFont(&fonts::Font2);
        canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        canvas.setTextDatum(bottom_center);
        canvas.drawString(FW_BUILD, W / 2, H - 1);
        canvas.pushSprite(0, 0);
        return;
    }

    // Header: id and battery.
    canvas.setFont(&fonts::Font4);
    canvas.setTextDatum(top_left);
    canvas.drawString(idText, 4, 2);
    char b[12];
    if (batteryPct <= 100) snprintf(b, sizeof(b), "%d%%%s", batteryPct, oarbat::usb() ? "+" : "");
    else snprintf(b, sizeof(b), "--");
    canvas.setTextDatum(top_right);
    canvas.setTextColor(batteryPct <= 15 ? TFT_RED : TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString(b, W - 4, 2);
    canvas.setFont(&fonts::Font2);
    snprintf(b, sizeof(b), "%.2f V", oarbat::millivolts() / 1000.0f);
    canvas.drawString(b, W - 4, 26);
    canvas.setTextDatum(top_left);
    snprintf(b, sizeof(b), "%u Hz", broadcastHz);
    canvas.drawString(b, 4, 26);
    canvas.setTextDatum(bottom_right);
    canvas.drawString("B: ID / battery   2x A: menu", W - 6, H - 1);
#ifdef OAR_CALIBRATION
    canvas.setTextDatum(top_center);
    canvas.setTextColor(oarcal::active() ? TFT_RED : TFT_ORANGE, TFT_BLACK);
    char cal[24];
    if (oarcal::active()) {
        unsigned seconds = (esp_timer_get_time() - oarcal::block.startUs) / 1000000;
        snprintf(cal, sizeof(cal), "REC %02u:%02u", seconds / 60, seconds % 60);
    } else {
        snprintf(cal, sizeof(cal), "CAL %s", oarcal::status());
    }
    canvas.drawString(cal, W / 2, 5);
#endif
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);

    // The oar angle on a scale of -90 to +90 degrees, with the last stroke's catch and finish.
    const int sx0 = 12, sx1 = W - 12, sy = 62;
    auto xOf = [&](float deg) {
        if (deg < -90) deg = -90;
        if (deg > 90) deg = 90;
        return sx0 + (int)((deg + 90.0f) / 180.0f * (sx1 - sx0));
    };
    canvas.drawFastHLine(sx0, sy, sx1 - sx0, TFT_DARKGREY);
    canvas.drawFastVLine(xOf(0), sy - 10, 21, TFT_DARKGREY);
    if (tracker.strokeCount() > 0) {
        const oartrack::Stroke& s = tracker.last();
        canvas.fillRect(xOf(s.finishDeg), sy - 3, xOf(s.catchDeg) - xOf(s.finishDeg), 7, 0x0320);  // dark green arc
        canvas.drawFastVLine(xOf(s.catchDeg), sy - 14, 29, TFT_GREEN);
        canvas.drawFastVLine(xOf(s.finishDeg), sy - 14, 29, TFT_CYAN);
    }
    canvas.fillTriangle(xOf(tracker.angleDeg()), sy - 8, xOf(tracker.angleDeg()) - 7, sy - 24, xOf(tracker.angleDeg()) + 7,
                        sy - 24, TFT_YELLOW);

    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(top_left);
    char line[40];
    if (tracker.strokeCount() > 0) {
        const oartrack::Stroke& s = tracker.last();
        float rate = tracker.rateSpm(nowS());
        snprintf(line, sizeof(line), "%.0f deg  %.0f..%.0f", s.catchDeg - s.finishDeg, s.finishDeg, s.catchDeg);
        canvas.drawString(line, 6, 84);
        if (rate > 0) snprintf(line, sizeof(line), "#%lu  %.0f spm", (unsigned long)tracker.strokeCount(), rate);
        else snprintf(line, sizeof(line), "#%lu", (unsigned long)tracker.strokeCount());
        canvas.drawString(line, 6, 102);
    } else {
        canvas.drawString(tracker.still() ? "still: rock the oar" : "no strokes yet", 6, 84);
    }
    canvas.setTextDatum(top_right);
    if (millis() - zeroFlashMs < 1500 && zeroFlashMs) {
        canvas.setTextColor(TFT_GREEN, TFT_BLACK);
        canvas.drawString("ZERO SET", W - 6, 102);
    } else if (buttonDown) {
        canvas.setTextColor(TFT_ORANGE, TFT_BLACK);
        canvas.drawString("hold: zero", W - 6, 102);
    } else if (!tracker.zeroed()) {
        canvas.setTextColor(TFT_DARKGREY, TFT_BLACK);
        canvas.drawString("A hold: zero", W - 6, 102);
    } else if (tracker.autoZeroed()) {
        canvas.setTextColor(TFT_DARKGREY, TFT_BLACK);
        canvas.drawString("auto zero", W - 6, 102);
    }
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.pushSprite(0, 0);
}

// ---- charge mode ------------------------------------------------------------------------------------------------
//
// The charger of the StickS3 has a fixed current and no way to set it, and everything the stick does while it
// charges (the radio sends 20-40 packets a second, the IMU runs at 100 Hz) is taken out of that current. So a stick that
// sits still on USB stops advertising and sleeps its screen, and only watches for being picked up, a button, or USB
// going away. It then also does not show on the Crew screen, which is fine at the dock.
constexpr uint32_t CHARGE_STILL_MS = 60000;  // sitting still on USB for this long
constexpr uint32_t CHARGE_POLL_MS = 100;
constexpr float CHARGE_WAKE_G = 0.10f;  // a change in the acceleration vector, so lifting or knocking it wakes it
bool chargeMode = false;
bool chargeAuto = true;
bool chargeForced = false;  // the 'c' command: charge mode without waiting for stillness (for testing)
uint32_t stillSinceMs = 0;
float chargeRef[3] = {0, 0, 0};

bool readAccel(float a[3]) {
    if (!M5.Imu.update()) return false;
    M5.Imu.getAccel(&a[0], &a[1], &a[2]);
    return true;
}

void enterChargeMode(uint32_t now) {
    oarserver::LocalAction guard;
    if (!guard.held) return;
    chargeMode = true;
    setScreen(false);
    if (adv && adv->isAdvertising()) adv->stop();
    for (int i = 0; i < 5 && !readAccel(chargeRef); i++) delay(10);
    Serial.printf("[oar] charge mode on (%d mV)\n", oarbat::millivolts());
    (void)now;
}

void leaveChargeMode(uint32_t now, const char* why) {
    chargeMode = false;
    chargeForced = false;
    stillSinceMs = 0;
    wakeScreen(now);
    Serial.printf("[oar] charge mode off: %s\n", why);
}

// One pass of the loop while in charge mode.
void chargeStep(uint32_t now) {
    static uint32_t lastCheck = 0, lastVbus = 0;
    if (M5.BtnA.isPressed() || M5.BtnB.isPressed()) return leaveChargeMode(now, "button");
    if (now - lastVbus >= 1000) {
        lastVbus = now;
        if (M5.Power.getVBUSVoltage() < 4000) return leaveChargeMode(now, "USB unplugged");
    }
    if (now - lastCheck >= CHARGE_POLL_MS) {
        lastCheck = now;
        float a[3];
        if (readAccel(a)) {
            float d = fabsf(a[0] - chargeRef[0]) + fabsf(a[1] - chargeRef[1]) + fabsf(a[2] - chargeRef[2]);
            if (d > CHARGE_WAKE_G) return leaveChargeMode(now, "moved");
            for (int i = 0; i < 3; i++) chargeRef[i] += 0.05f * (a[i] - chargeRef[i]);  // follow slow drift
        }
    }
}

void menuAction(oarmenu::Menu::Action action) {
    if (action == oarmenu::Menu::None) {
        menuError = nullptr;
        return;
    }
    oarserver::LocalAction guard;
    if (!guard.held) return;
    menuError = nullptr;
    if (action == oarmenu::Menu::TogglePage) {
        page = (page + 1) % 3;
    } else if (action == oarmenu::Menu::ApplyRate) {
        menuError = applyRate(oarmenu::rates[menu.selected]);
    } else if (action == oarmenu::Menu::ForgetTab) {
        if (!oarserver::forget()) menuError = "Unlink failed";
#ifdef OAR_CALIBRATION
        else history = {};
    } else if (action == oarmenu::Menu::StartCal || action == oarmenu::Menu::StopCal) {
        page = 0;
        if (action == calibrationAction()) menuError = setRecorder(action == oarmenu::Menu::StartCal);
        if (menuError) menu.selected = oarmenu::Menu::Back;
    } else if (action == oarmenu::Menu::DeleteCal && oarcal::hasRecording()) {
        // Only erase on explicit confirmation, never on Start or Stop.
        drawEraseProgress(0);
        if (!oarcal::erase(drawEraseProgress)) {
            menu.selected = oarmenu::Menu::Back;
            menuError = "Erase failed - check USB";
        }
        wakeScreen(millis());
#endif
    } else if (action == oarmenu::Menu::Shutdown) {
        if (recordingCalibration()) menuError = "Stop recording first";
        if (!menuError) {
            if (adv) adv->stop();
            M5.Power.powerOff();
        }
    }
    if (menuError) menu.open = true;
}

void serialCommands(uint32_t now) {
    // USB serial commands for testing: h = print the battery log, x = clear it, s = screen on/off,
    // c = charge mode on/off (on USB; it ends when the stick is moved).
    while (Serial.available()) {
        int c = Serial.read();
        if (oarserver::busy()) continue;
#ifdef OAR_CALIBRATION
        if (c == 'K') {
            oarserver::LocalAction guard;
            if (!guard.held) continue;
            Serial.setTxTimeoutMs(250);
            oarcal::command();
            Serial.setTxTimeoutMs(0);
            continue;
        }
#endif
        if (c == 'h') oarbat::dump(Serial);
        else if (c == 'x') { oarbat::clear(); Serial.println("[bat-hist] cleared"); }
        else if (c == 's') { if (screenOn) setScreen(false); else wakeScreen(now); }
        else if (c == 'n') {  // toggle automatic charge mode, for comparing charging speed (until the next start)
            chargeAuto = !chargeAuto;
            Serial.printf("[oar] automatic charge mode %s\n", chargeAuto ? "on" : "off");
        }
        else if (c == 'c' && !recordingCalibration()) {
            if (chargeMode) leaveChargeMode(now, "command");
            else { chargeForced = true; enterChargeMode(now); }
        }
        else if (c == 'r') {  // the power chip's registers, to see how it is set up
            uint8_t reg[0x2C] = {0};
            M5.In_I2C.readRegister(0x6E, 0x00, reg, sizeof(reg), 100000);
            for (int i = 0; i < (int)sizeof(reg); i += 8) {
                Serial.printf("[pm1] %02X:", i);
                for (int k = i; k < i + 8 && k < (int)sizeof(reg); k++) Serial.printf(" %02X", reg[k]);
                Serial.println();
            }
            Serial.printf("[pm1] charging %d state %d usb %d vbus %d\n", (int)M5.Power.isCharging(),
                          (int)M5.Power.getChargeState(), (int)oarbat::usb(), (int)M5.Power.getVBUSVoltage());
        }
    }
}

}  // namespace

void setup() {
    // 80 MHz is plenty for 100 Hz of IMU maths and keeps the radio running; the stick lives on a 250 mAh cell.
    setCpuFrequencyMhz(80);

    auto cfg = M5.config();
    cfg.serial_baudrate = 115200;
    cfg.internal_imu = true;
    // Leave the 5 V boost converter (Grove, Hat and IR power) off. M5Unified switches it on by default; it
    // drains the cell and, with USB plugged in, fights the USB supply, so the stick barely charged.
    cfg.output_power = false;
    M5.begin(cfg);
    Serial.setTxTimeoutMs(0);
    M5.Imu.setCalibration(0, 0, 0);  // the tracker finds the gyro bias itself

    M5.Display.setRotation(1);  // landscape
    M5.Display.setBrightness(SCREEN_BRIGHTNESS);
    canvas.setColorDepth(16);
    canvas.createSprite(M5.Display.width(), M5.Display.height());
    screenUntil = millis() + BOOT_SCREEN_MS;

    oarbat::begin();
    batteryPct = (uint8_t)oarbat::percent();

    stickId = makeId();
#ifdef OAR_CALIBRATION
    oarcal::begin(stickId);
#endif
    char idText[5];
    oarproto::idText(stickId, idText);
    Serial.printf("\n[oar] stick %s, build %s, imu %d, %d MHz, battery %d mV %d%%\n", idText, FW_BUILD,
                  (int)M5.Imu.getType(), (int)getCpuFrequencyMhz(), oarbat::millivolts(), oarbat::percent());
    bleBegin();
#ifndef OAR_CALIBRATION
    oarupdate::beginTrial();
    bootTestStart = millis();
#endif
}

void localButtons(uint32_t now, bool down) {
    bool screenWasOn = screenOn;
    static bool wakeB = false;
    if (M5.BtnB.wasPressed()) wakeB = !screenWasOn;
    if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed()) wakeScreen(now);
    if (down || M5.BtnB.isPressed()) screenUntil = now + SCREEN_ON_MS;
    bool clickA = M5.BtnA.wasClicked();
    auto action = menu.updateA(now, broadcastHz, clickA, calibrationAction(), oarserver::linked);
    if (clickA) menuAction(action);
    else if (M5.BtnB.wasClicked() && !wakeB) menuAction(menu.clickB());
    if (!menu.open && down && !zeroDone && M5.BtnA.pressedFor(ZERO_HOLD_MS)) {
        tracker.zero();
        zeroDone = true;
        zeroFlashMs = now ? now : 1;
        wakeScreen(now);
        Serial.println("[oar] zero set");
    }
    if (!down) zeroDone = false;
#ifdef OAR_CALIBRATION
    // One action per hold, even if the display was asleep. A saved log
    // cannot be overwritten by a second hold or by cycling power.
    static bool holdUsed = false;
    if (!M5.BtnB.isPressed()) holdUsed = false;
    if (!menu.open && !holdUsed && M5.BtnB.pressedFor(2000)) {
        oarserver::LocalAction guard;
        if (!guard.held) return;
        holdUsed = true;
        page = 0;
        oarcal::toggle(M5.Imu.getType(), FW_BUILD);
        wakeScreen(now);
    }
#endif
    if (screenOn && (int32_t)(now - screenUntil) > 0) setScreen(false);
}

void loop() {
    M5.update();
    uint32_t now = millis();
    if (chargeMode && oarserver::busy()) leaveChargeMode(now, "connection");
    if (chargeMode) {
        chargeStep(now);
        oarbat::update(now, false, true);
        serialCommands(now);
        delay(20);
        return;
    }
    readImu();
#ifndef OAR_CALIBRATION
    // Never report a new version to a reconnecting Tab until its IMU has
    // produced live samples and the first connectable advertisement works.
    if (oarupdate::trial) {
        if (goodSamples >= 10 && controlReady && broadcast.due(now, broadcastHz)) buildAndAdvertise(false);
        oarupdate::testBoot(now - bootTestStart, goodSamples, controlReady && advertised);
        delay(1);
        return;
    }
#endif
    bool down = M5.BtnA.isPressed();
    static bool consumeRelease = false;
    if (oarserver::busy()) {
        if (adv->isAdvertising()) adv->stop();
        consumeRelease = true;
        menu.close();
        menuError = nullptr;
        wakeScreen(now);
        auto result = oarserver::poll(now, batteryPct, codeDrawn && M5.BtnA.wasPressed(),
                                      M5.BtnB.wasPressed(), handleCommand);
        if (result == oarserver::Restart) ESP.restart();
        if (result == oarserver::Shutdown && !recordingCalibration()) M5.Power.powerOff();
        if (!oarserver::busy()) codeDrawn = false;
    } else if (consumeRelease) {
        // An approval/cancel press cannot become a menu, zero or CAL action.
        if (!down && !M5.BtnB.isPressed()) consumeRelease = zeroDone = false;
    } else localButtons(now, down);

    static uint32_t lastDraw = 0, lastLog = 0;
    oarbat::update(now, screenOn);
    int pct = oarbat::percent();
    batteryPct = pct >= 0 && pct <= 100 ? (uint8_t)pct : 255;
    if (!oarserver::busy() && chargeAuto && !menu.open && !recordingCalibration() &&
        oarbat::usb() && tracker.still() && !down) {
        if (!stillSinceMs) stillSinceMs = now ? now : 1;
        if (now - stillSinceMs >= CHARGE_STILL_MS) {
            enterChargeMode(now);
            return;
        }
    } else {
        stillSinceMs = 0;
    }
    if (adv && !oarserver::busy() && broadcast.due(now, broadcastHz))
        buildAndAdvertise(down && !menu.open && !consumeRelease);
    static bool drewBattery = false;
    bool batteryPage = page == 2 && !menu.open && !oarserver::busy();
    if (screenOn && (batteryPage != drewBattery || now - lastDraw >= (batteryPage ? 1000 : DRAW_PERIOD_MS))) {
        drewBattery = batteryPage;
        lastDraw = now;
        draw(down);
    }
    if (now - lastLog >= 5000) {
        lastLog = now;
        Serial.printf("[oar] angle %.1f feather %.0f tilt %.1f strokes %lu rate %.1f still %d zero %s bat %u%% %d mV%s screen %d\n",
                      tracker.angleDeg(), tracker.featherNowDeg(), tracker.tiltNowDeg(),
                      (unsigned long)tracker.strokeCount(), tracker.rateSpm(nowS()), tracker.still(),
                      tracker.autoZeroed() ? "auto" : tracker.zeroed() ? "hand" : "no", batteryPct, oarbat::millivolts(),
                      oarbat::usb() ? " usb" : "", screenOn);
    }
    serialCommands(now);
    delay(1);
}