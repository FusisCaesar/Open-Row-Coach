// Oar sensor for the M5Stack StickS3. See ../README.md ("Oar sensors") and oar_tracker.h.
//
// Fasten the stick to the oar, anywhere and in any direction, with its screen where the rower can see
// it. After a dozen or so strokes it finds square to the boat itself; holding the front button for two
// seconds with the oar square sets the angle to zero by hand instead.
// The stick tells OpenRowCoach the angle of the oar and, for every stroke, when its catch and finish were,
// by Bluetooth advertisements: nothing is paired, nothing connects.

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <esp_mac.h>
#include <esp_timer.h>

#include <algorithm>

#include "oar_battery.h"
#include "oar_protocol.h"
#include "oar_tracker.h"

#ifndef FW_BUILD
#define FW_BUILD "unknown build"  // set by version.py: git commit and build date
#endif

namespace {

constexpr uint32_t IMU_PERIOD_US = 10000;  // 100 Hz
constexpr uint32_t ADV_PERIOD_MS = 50;
constexpr uint32_t DRAW_PERIOD_MS = 100;
constexpr uint32_t ZERO_HOLD_MS = 2000;
// The screen is the biggest consumer after the radio, so it sleeps when nobody is looking: it is on for a
// minute after the start and for 30 s after every button press. OpenRowCoach shows the battery of every stick.
constexpr uint32_t BOOT_SCREEN_MS = 60000;
constexpr uint32_t SCREEN_ON_MS = 30000;
constexpr uint8_t SCREEN_BRIGHTNESS = 80;

oartrack::Tracker tracker;
M5Canvas canvas(&M5.Display);
bool screenOn = true;
uint32_t screenUntil = 0;

void setScreen(bool on) {
    if (on == screenOn) return;
    screenOn = on;
    if (on) {
        M5.Display.wakeup();
        M5.Display.setBrightness(SCREEN_BRIGHTNESS);
    } else {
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
int page = 0;           // 0 angle, 1 big id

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

void bleBegin() {
    NimBLEDevice::init("OAR");
    NimBLEDevice::setPower(9);  // dBm: the stick may be a few metres from OpenRowCoach, with a rower in between
    adv = NimBLEDevice::getAdvertising();
    adv->setConnectableMode(BLE_GAP_CONN_MODE_NON);
    adv->enableScanResponse(false);
    adv->setMinInterval(80);  // 50 ms, in units of 0.625 ms
    adv->setMaxInterval(80);
}

void advertise(const oarproto::Packet2& p) {
    uint8_t buf[2 + sizeof(oarproto::Packet2)];
    buf[0] = oarproto::COMPANY_ID & 0xFF;
    buf[1] = oarproto::COMPANY_ID >> 8;
    memcpy(buf + 2, &p, sizeof(p));
    NimBLEAdvertisementData data;
    data.setFlags(0x06);  // general discoverable, no classic Bluetooth
    data.setManufacturerData(buf, sizeof(buf));
    adv->setAdvertisementData(data);
    if (!adv->isAdvertising()) adv->start();
}

void buildAndAdvertise(bool buttonDown) {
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
    p.flags = (buttonDown ? oarproto::FLAG_BUTTON : 0) | (tracker.zeroed() ? oarproto::FLAG_ZEROED : 0) |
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
    tracker.update(nowS(), a, w);
}

void draw(bool buttonDown) {
    const int W = canvas.width(), H = canvas.height();
    char idText[5];
    oarproto::idText(stickId, idText);
    canvas.fillSprite(TFT_BLACK);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);

    if (page == 1) {
        canvas.setTextDatum(middle_center);
        canvas.setTextSize(1);
        canvas.setFont(&fonts::Font4);
        canvas.drawString("OAR", W / 2, 18);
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
// charges (the radio sends 20 packets a second, the IMU runs at 100 Hz) is taken out of that current. So a stick that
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

void serialCommands(uint32_t now) {
    // USB serial commands for testing: h = print the battery log, x = clear it, s = screen on/off,
    // c = charge mode on/off (on USB; it ends when the stick is moved).
    while (Serial.available()) {
        int c = Serial.read();
        if (c == 'h') oarbat::dump(Serial);
        else if (c == 'x') { oarbat::clear(); Serial.println("[bat-hist] cleared"); }
        else if (c == 's') { if (screenOn) setScreen(false); else wakeScreen(now); }
        else if (c == 'n') {  // toggle automatic charge mode, for comparing charging speed (until the next start)
            chargeAuto = !chargeAuto;
            Serial.printf("[oar] automatic charge mode %s\n", chargeAuto ? "on" : "off");
        }
        else if (c == 'c') {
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
    char idText[5];
    oarproto::idText(stickId, idText);
    Serial.printf("\n[oar] stick %s, build %s, imu %d, %d MHz, battery %d mV %d%%\n", idText, FW_BUILD,
                  (int)M5.Imu.getType(), (int)getCpuFrequencyMhz(), oarbat::millivolts(), oarbat::percent());
    bleBegin();
}

void loop() {
    M5.update();
    uint32_t now = millis();
    if (chargeMode) {
        chargeStep(now);
        oarbat::update(now, false, true);
        serialCommands(now);
        delay(20);
        return;
    }
    readImu();

    bool down = M5.BtnA.isPressed();
    bool screenWasOn = screenOn;
    if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed()) wakeScreen(now);
    if (down) screenUntil = now + SCREEN_ON_MS;  // stay on while the button is held
    if (down && !zeroDone && M5.BtnA.pressedFor(ZERO_HOLD_MS)) {
        tracker.zero();
        zeroDone = true;
        zeroFlashMs = now ? now : 1;
        wakeScreen(now);
        Serial.println("[oar] zero set");
    }
    if (!down) zeroDone = false;
    // The click that wakes the screen only wakes it.
    if (M5.BtnB.wasClicked() && screenWasOn) page = 1 - page;
    if (screenOn && (int32_t)(now - screenUntil) > 0) setScreen(false);

    static uint32_t lastAdv = 0, lastDraw = 0, lastLog = 0;
    oarbat::update(now, screenOn);
    int pct = oarbat::percent();
    batteryPct = pct >= 0 && pct <= 100 ? (uint8_t)pct : 255;
    if (chargeAuto && oarbat::usb() && tracker.still() && !down) {
        if (!stillSinceMs) stillSinceMs = now ? now : 1;
        if (now - stillSinceMs >= CHARGE_STILL_MS) {
            enterChargeMode(now);
            return;
        }
    } else {
        stillSinceMs = 0;
    }
    if (now - lastAdv >= ADV_PERIOD_MS) {
        lastAdv = now;
        buildAndAdvertise(down);
    }
    if (screenOn && now - lastDraw >= DRAW_PERIOD_MS) {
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