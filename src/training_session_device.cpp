#include "board.h"
#include "gps_nav.h"
#include "hr.h"
#include "metrics.h"
#include "training_session.h"

namespace training {

namespace {

class DevicePlatform : public Platform {
public:
    int64_t nowUs() override { return board::nowUs(); }

    Sensors sensors() override {
        Sensors s;
        gps::Snapshot g = gps::get();
        s.gpsValid = g.fix;
        s.distanceM = g.distance;
        hr::Snapshot h = hr::get();
        s.hrValid = h.state == hr::State::Connected && h.bpm > 0;
        s.hr = s.hrValid ? (uint16_t)h.bpm : 0;
        return s;
    }

    bool recording() override { return metrics::view().state == metrics::State::Running; }

    bool startRecording() override {
        metrics::start();
        return recording();
    }

    void stopRecording() override { metrics::stop(); }
    void lap() override { metrics::lap(); }
    int lapNumber() override { return metrics::view().lapNumber; }
    void note(const char* key, const char* value) override { metrics::note(key, value); }
};

DevicePlatform platform;
// Holds every result of a program (about 30 kB), so it stays in static storage.
Session instance(platform);

}  // namespace

namespace session {

ArmResult arm(const Program& program) { return instance.arm(program); }
void cancel() { instance.cancel(); }
bool active() { return instance.active(); }
bool ownsSession() { return instance.ownsSession(); }
bool finished() { return instance.finished(); }
void dismiss() { instance.dismiss(); }
View view() { return instance.view(); }
const Controller& controller() { return instance.controller(); }

void update() { instance.update(); }
void onCatch(int64_t catchUs) { instance.onCatch(catchUs); }
void beforeStop(int64_t nowUs) { instance.beforeStop(nowUs); }
bool blocksStart() { return instance.blocksStart(); }
bool blocksLap() { return instance.blocksLap(); }

}  // namespace session

}  // namespace training
