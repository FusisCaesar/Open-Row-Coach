// Stand-ins for the hardware modules: camera, heart rate, I2C bus, clock and system load. The IMU and GPS
// code is the firmware's own (src/imu_stroke.cpp, src/gps_nav.cpp), fed by stubs/replay.cpp.
#include <time.h>

#include "board.h"
#include "camera.h"
#include "hr.h"
#include "replay.h"
#include "rtclock.h"
#include "sysinfo.h"

namespace camera {
void begin() {}
void setActive(bool) {}
bool active() { return false; }
Status status() { return Status::Off; }
bool draw(int, int, int, int, bool, bool) { return false; }
float fps() { return 0; }
}  // namespace camera

namespace board {
SemaphoreHandle_t i2cMutex = nullptr;
}

// The heart rate strap: always connected, reading the recording's heart rate.
namespace hr {
void begin() {}
void startPairing() {}
void forget() {}
bool hasSaved() { return true; }
bool pairing() { return false; }
bool pairFound() { return false; }
Pause pauseForWifi() { return Pause::Stopped; }
bool wifiPaused() { return false; }
void resumeAfterWifi() {}
Diagnostics diagnostics() { return {}; }
Snapshot get() {
    Snapshot s;
    s.state = State::Connected;
    s.bpm = demo::replayHr();
    strlcpy(s.name, "Demo strap", sizeof(s.name));
    return s;
}
const char* stateName(State s) {
    static const char* const names[] = {"off", "scanning", "connecting", "connected", "lost"};
    return names[(int)s];
}
}  // namespace hr

namespace rtclock {
void begin() {}
void update() {}
bool valid() { return true; }
const char* source() { return "demo"; }
bool isoUtc(char* out, size_t len) {
    time_t now = time(nullptr);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    return strftime(out, len, "%Y-%m-%dT%H:%M:%SZ", &tmv) > 0;
}
time_t parseIsoUtc(const char* iso) {
    struct tm tmv = {};
    if (!strptime(iso, "%Y-%m-%dT%H:%M:%SZ", &tmv)) return 0;
    return timegm(&tmv);
}
void localText(time_t t, char* out, size_t len) {
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(out, len, "%Y-%m-%d %H:%M", &tmv);
}
}  // namespace rtclock

namespace sysinfo {
void update() {}
Info get() { return {}; }
const char* resetReason() { return "DEMO"; }
}  // namespace sysinfo
