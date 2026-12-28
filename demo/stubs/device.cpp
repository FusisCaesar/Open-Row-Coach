// Stand-ins for the hardware modules: camera, GPS, heart rate, IMU, clock and system load. They
// report "nothing connected" until a later step feeds the recording through the real logic.
#include <time.h>

#include "camera.h"
#include "gps_nav.h"
#include "hr.h"
#include "imu_stroke.h"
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

namespace gps {
void begin() {}
Snapshot get() { return {}; }
}  // namespace gps

namespace hr {
void begin() {}
void startPairing() {}
void forget() {}
bool hasSaved() { return false; }
bool pairing() { return false; }
bool pairFound() { return false; }
Pause pauseForWifi() { return Pause::Stopped; }
bool wifiPaused() { return false; }
void resumeAfterWifi() {}
Diagnostics diagnostics() { return {}; }
Snapshot get() { return {}; }
const char* stateName(State s) {
    static const char* const names[] = {"off", "scanning", "connecting", "connected", "lost"};
    return names[(int)s];
}
}  // namespace hr

namespace imu {
void begin(const StrokeParams&, bool) {}
void setParams(const StrokeParams&) {}
void setFusionEnabled(bool) {}
void setGpsSpeed(float, bool) {}
bool popStroke(StrokeEvent&) { return false; }
bool popCycle(anatomy::Cycle&) { return false; }
Live live() { return {}; }
int copyPlot(PlotPoint*, int) { return 0; }
}  // namespace imu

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
