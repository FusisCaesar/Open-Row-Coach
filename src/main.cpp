#include <M5Unified.h>

#include "board.h"
#include "camera.h"
#include "cloud.h"
#include "display_fb.h"
#include "gps_nav.h"
#include "hr.h"
#include "imu_stroke.h"
#include "logger.h"
#include "map_data.h"
#include "map_job.h"
#include "metrics.h"
#include "net.h"
#include "nvs_backup.h"
#include "oars.h"
#include "ota.h"
#include "remote.h"
#include "rtclock.h"
#include "segments.h"
#include "settings.h"
#include "startup_ui.h"
#include "startup_touch.h"
#include "sysinfo.h"
#include "targets.h"
#include "track.h"
#include "training_session.h"
#include "training_store.h"
#include "ui.h"

// The screens are drawn from loop(). The picture tiles on the Main screen (stroke graph, oars) draw deeper than the
// default 8 KB allows (stack protection fault).
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

namespace {
// Only the sampler calls M5.update during startup. The main loop takes over
// under the same I2C lock before the first normal rowing frame.
bool sampling = false;
StartupTouch<m5::touch_detail_t> touches;
uint32_t samples = 0, longestPoll = 0, contacts = 0;

void sampleStartup(void*) {
    uint32_t last = millis();
    for (;;) {
        {
            board::I2CLock lock;
            if (!sampling) break;
            M5.update();
            auto point = M5.Touch.getDetail();
            touches.sample(point);
            uint32_t now = millis();
            if (now - last > longestPoll) longestPoll = now - last;
            last = now;
            ++samples;
            if (point.wasPressed()) ++contacts;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    vTaskDelete(nullptr);
}
}  // namespace

m5::touch_detail_t startup::readTouch() {
    board::I2CLock lock;
    if (!sampling) return M5.Touch.getDetail();
    auto point = touches.take();
    if (touches.latest.wasPressed()) touches.latest.state = m5::touch_state_t::touch;
    return point;
}

void setup() {
    auto c = M5.config();
    c.serial_baudrate = 115200;
    c.internal_imu = true;
    M5.begin(c);
    // With the USB cable in but no program reading the port, every print would wait for the timeout.
    Serial.setTxTimeoutMs(0);
    board::begin();

#ifndef FW_BUILD
#define FW_BUILD "unknown"
#endif
    Serial.printf("\n[boot] OpenRowCoach, build %s\n", FW_BUILD);
    Serial.printf("[boot] reset reason %s (%d)\n", sysinfo::resetReason(), (int)esp_reset_reason());
#if SIM_MODE
    Serial.println("[boot] SIMULATION build: synthetic strokes and GPS");
#endif

    // 5 V on the Grove port powers the GPS; its two signal pins become a UART.
    M5.Power.setExtOutput(true);
    M5.Ex_I2C.release();

    rtclock::begin();
    logger::begin();
    nvs_backup::begin();
    settings::begin();
    ui::splash();
    net::begin();
    cloud::begin();
    targets::begin();
    segments::begin();
    training_store::begin();
    const Settings& s = settings::get();
    logger::setRawEnabled(s.rawLog);
    mapdata::begin();  // scan the SD card before the GPS task (the simulator centres on the map)
    track::begin();
    imu::begin(s.strokeParams(), s.fusion);
    gps::begin();
    remote::begin();
    oars::begin();
    net::reserveBootCheck();
    hr::begin();
    metrics::begin();
    ui::begin();
    ota::begin();
    sampling = true;
    if (xTaskCreatePinnedToCore(sampleStartup, "boot-touch", 4096, nullptr, 3, nullptr, 1) != pdPASS)
        sampling = false;  // fall back to polling in loop()
}

static void printStatus() {
    static uint32_t last = 0;
    if (millis() - last < 5000) return;
    last = millis();
    imu::Live l = imu::live();
    gps::Snapshot g = gps::get();
    hr::Snapshot h = hr::get();
    Serial.printf("[status] imu %.1f Hz ovr %lu acc(%+.4f %+.4f %+.4f) rms %.4f thr %.3f skew %+.2f sign %+d "
                  "dir %s corr %+.2f axis(%+.2f %+.2f %+.2f) rate %.1f | gps lag %.2f s (%s, r %.2f) "
                  "conn %d fix %d %.1f Hz %.2f m/s "
                  "%d sats dist %.1f | hr %s %d bpm | cam %d %.1f fps | map %s trk %d | heap %lu psram %lu | "
                  "up %lus rst %s(%d)\n",
                  l.sampleHz, (unsigned long)l.overruns, l.accel[0], l.accel[1], l.accel[2], l.rms, l.threshold,
                  l.skew, l.sign, l.directionFromGps ? "gps" : "skew", l.gpsCorrelation, l.axis[0], l.axis[1],
                  l.axis[2], l.rate, l.gpsLagS, l.gpsLagMeasured ? "measured" : "start", l.gpsLagCorrelation,
                  g.connected, g.fix, g.updateHz,
                  g.speed, g.sats, g.distance, hr::stateName(h.state), h.bpm, (int)camera::status(), camera::fps(),
                  mapdata::loaded() ? mapdata::current().name : "-", track::count(),
                  (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getFreePsram(), millis() / 1000,
                  sysinfo::resetReason(), (int)esp_reset_reason());
    if (oars::hasSaved()) {
        char line[448];
        oars::describe(line, sizeof(line));
        Serial.printf("[oars] %s\n", line);
    }
}

// Power button diagnostic ('K'). OpenRowCoach has no software view of its Power button: M5Unified reads none. This
// watches the input state of both PI4IOE5V6408 expanders (0x43 and 0x44, register 0x0F) for PROBE_MS and prints
// every change, so a press that reaches one of their pins shows up as a flipped bit. A press that only reaches
// the power controller or the reset line prints nothing; the reset reason of the next boot says which of those.
static constexpr uint32_t PROBE_MS = 10000;
static constexpr uint32_t PROBE_PERIOD_MS = 20;
static constexpr uint8_t PI4IOE_IN_STATE = 0x0F;
static bool probeRunning = false;
static uint32_t probeStartMs = 0;

static void powerProbeStart() {
    probeStartMs = millis();
    probeRunning = true;
    Serial.printf("[pwrprobe] watching the expander inputs for %lu s: press the Power button now\n",
                  (unsigned long)(PROBE_MS / 1000));
}

static void powerProbe() {
    static uint32_t lastReadMs = 0;
    static int last[2] = {-1, -1};
    if (!probeRunning) {
        last[0] = last[1] = -1;
        return;
    }
    uint32_t now = millis();
    if (now - probeStartMs > PROBE_MS) {
        probeRunning = false;
        Serial.println("[pwrprobe] done");
        return;
    }
    if (now - lastReadMs < PROBE_PERIOD_MS) return;
    lastReadMs = now;
    int v[2];
    {
        board::I2CLock lock;
        for (int i = 0; i < 2; i++) v[i] = M5.getIOExpander(i).readRegister8(PI4IOE_IN_STATE);
    }
    for (int i = 0; i < 2; i++) {
        if (v[i] == last[i]) continue;
        // The first read prints the starting state; later ones show which pins changed.
        Serial.printf("[pwrprobe] %6lu ms  0x%02X = 0x%02X", (unsigned long)(now - probeStartMs), 0x43 + i, v[i]);
        if (last[i] >= 0) Serial.printf("  changed 0x%02X", v[i] ^ last[i]);
        Serial.println();
        last[i] = v[i];
    }
}

// Binary transfers need writes to wait for buffer space; with no timeout the USB driver drops what doesn't fit.
static constexpr uint32_t BINARY_TX_TIMEOUT_MS = 200;

// 'S' sends the screen as raw RGB565 (see tools/screenshot.py), 't' opens the target list,
// 's' opens the segment list,
// 'D' lists the SD session files,
// 'U path size crc' uploads a file (see tools/send_file.py), 'W ssid password' joins Wi-Fi,
// 'T x y' / 'P x y' / 'Z x0 y0 x1 y1' simulate a tap / hold / drag, 'F' then 'Y' within 10 s formats the SD card,
// 'B path' downloads a file (see tools/fetch.py), 'h' pairs a heart rate sensor;
// 'K' watches the expander inputs for 10 s while you press the Power button (see powerProbe),
// 'J' verifies a complete tablet OTA download without writing or rebooting,
// '1'..'7' simulate the Shelly button (single, double, triple, long, double long, triple long, hold); other keys go to ui::command.
static void serialCommands() {
    static uint32_t formatArmedMs = 0;
    while (Serial.available()) {
        char c = Serial.read();
        if (c == 'J') {
            ota::verifyDownload();
            continue;
        }
        if (c == 'h') {
            hr::startPairing();
            continue;
        }
        if (c == 'K') {
            powerProbeStart();
            continue;
        }
        if (c == 'D') {
            logger::listFiles(Serial, 3);
            continue;
        }
        if (c == 'U') {
            // Rest of the line: " <path> <size> <crc32hex>", then size raw bytes follow.
            String line = Serial.readStringUntil('\n');
            char path[80];
            unsigned long size = 0, crc = 0;
            if (sscanf(line.c_str(), " %79s %lu %lx", path, &size, &crc) == 3) {
                bool ok = logger::receiveFile(Serial, path, size, crc, Serial);
                // Pick up a newly uploaded map without a reboot.
                if (ok && strstr(path, ".rmap")) mapdata::begin();
            } else {
                Serial.println("[upload] ERR bad header");
            }
            continue;
        }
        if (c == 'B') {
            String line = Serial.readStringUntil('\n');
            line.trim();
            Serial.setTxTimeoutMs(BINARY_TX_TIMEOUT_MS);
            logger::sendFile(Serial, line.c_str());
            Serial.setTxTimeoutMs(0);
            continue;
        }
        if (c == 'W') {
            // " <ssid> <password>" or " <ssid>|<password>"; empty reconnects with the stored network.
            String line = Serial.readStringUntil('\n');
            line.trim();
            int sep = line.indexOf('|');
            if (sep < 0) sep = line.indexOf(' ');
            String ssid = sep < 0 ? line : line.substring(0, sep);
            String pass = sep < 0 ? String() : line.substring(sep + 1);
            net::connect(ssid.c_str(), pass.c_str(), Serial);
            continue;
        }
        if (c == 'T' || c == 'P' || c == 'Z') {
            // Simulated touch: "T x y" taps, "P x y" presses and holds, "Z x0 y0 x1 y1" drags.
            String line = Serial.readStringUntil('\n');
            int v[4];
            int n = sscanf(line.c_str(), " %d %d %d %d", &v[0], &v[1], &v[2], &v[3]);
            if (c == 'T' && n == 2) ui::tap(v[0], v[1]);
            else if (c == 'P' && n == 2) ui::hold(v[0], v[1]);
            else if (c == 'Z' && n == 4) ui::drag(v[0], v[1], v[2], v[3]);
            continue;
        }
        if (c == 'F') {
            formatArmedMs = millis();
            Serial.println("[format] erases the whole SD card; send Y within 10 s to confirm");
            continue;
        }
        if (c == 'Y') {
            bool armed = formatArmedMs && millis() - formatArmedMs < 10000;
            formatArmedMs = 0;
            if (armed && logger::formatCard(Serial)) {
                Serial.println("[format] restarting");
                Serial.flush();
                delay(200);
                ESP.restart();
            }
            continue;
        }
        if (c != 'S') {
            ui::command(c);
            continue;
        }
        int w = M5.Display.width(), h = M5.Display.height();
        static uint16_t row[1280];
        fb::syncForRead();
        Serial.setTxTimeoutMs(BINARY_TX_TIMEOUT_MS);
        Serial.printf("SCREENSHOT %d %d\n", w, h);
        for (int y = 0; y < h; y++) {
            M5.Display.readRect(0, y, w, 1, row);
            const uint8_t* p = (const uint8_t*)row;
            size_t left = w * 2;
            while (left) {
                size_t n = Serial.write(p, left);
                p += n;
                left -= n;
                if (!n) delay(1);
            }
        }
        Serial.flush();
        Serial.setTxTimeoutMs(0);
    }
}

void loop() {
    static uint32_t lastLoop = 0, lastReport = 0, longestLoop = 0;
    uint32_t polls = 0, gap = 0, presses = 0;
    {
        board::I2CLock lock;
        if (sampling) {
            uint32_t now = millis();
            if (lastLoop && now - lastLoop > longestLoop) longestLoop = now - lastLoop;
            lastLoop = now;
            if (!startup::active() || now - lastReport >= 2000) {
                polls = samples;
                gap = longestPoll;
                presses = contacts;
                samples = longestPoll = contacts = 0;
                lastReport = now;
            }
            if (!startup::active()) sampling = false;
        }
        if (!sampling) M5.update();
    }
    if (polls) {
        Serial.printf("[boot-touch] samples=%lu contacts=%lu maxPoll=%lums maxLoop=%lums\n",
                      (unsigned long)polls, (unsigned long)presses, (unsigned long)gap, (unsigned long)longestLoop);
        longestLoop = 0;
    }
    rtclock::update();
    metrics::update();
    training::session::update();
    oars::update();
    sysinfo::update();
    ui::loop();
    printStatus();
    serialCommands();
    powerProbe();
    net::loop(Serial);
    cloud::pollStrava(!startup::active() && metrics::view().state != metrics::State::Running &&
                      !logger::sessionOpen() && !logger::closing() && !mapjob::busy() && !ota::busy() &&
                      !net::setupActive() && !net::transferring() && !hr::pairing() && !remote::pairing() &&
                      oars::pairingSeat() < 0);
    nvs_backup::poll();
    vTaskDelay(pdMS_TO_TICKS(10));
}
