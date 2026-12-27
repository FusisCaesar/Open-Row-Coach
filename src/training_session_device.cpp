#include <Arduino.h>
#include <esp_heap_caps.h>
#include <new>
#include <time.h>

#include <string.h>

#include "board.h"
#include "gps_nav.h"
#include "hr.h"
#include "logger.h"
#include "metrics.h"
#include "rtclock.h"
#include "training_history.h"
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

    // The recording is named after the training, without the race suffix.
    bool startRecording() override {
        logger::setSessionLabel(name, false);
        metrics::start();
        logger::setSessionLabel("");
        return recording();
    }

    void stopRecording() override { metrics::stop(); }
    void lap() override { metrics::lap(); }
    int lapNumber() override { return metrics::view().lapNumber; }
    void note(const char* key, const char* value) override { metrics::note(key, value); }

    char name[NAME_LEN] = "";
};

DevicePlatform platform;
// This ~30 KiB result store used to occupy internal DMA RAM even while idle.
// It is never used from an ISR. Construct it once after PSRAM is available,
// leaving internal RAM for the radio and hardware AES during HTTPS transfers.
Session& instance() {
    static Session* const session = [] {
        void* mem = heap_caps_malloc(sizeof(Session), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return mem ? new (mem) Session(platform) : new Session(platform);
    }();
    return *session;
}

// The results of a finished training go to the SD card as one more file of its recording.
struct Pending {
    bool tracking = false;  // armed and not yet saved
    int session = -1;
    int64_t when = 0;
    char name[NAME_LEN] = "";
} pending;

void saveResults() {
    if (!pending.tracking) return;
    pending.tracking = false;
    if (pending.session < 0) return;
    if (!training_history::save(instance().controller(), pending.name, pending.session, pending.when))
        Serial.printf("[training] results of S%04d not saved\n", pending.session);
}

// Called when the controller is done: wait for the recording's files to close first.
void saveWhenClosed(bool force) {
    if (!pending.tracking || !instance().finished()) return;
    if (force) logger::flushAll(3000);
    else if (logger::sessionOpen() || logger::closing()) return;
    saveResults();
}

}  // namespace

namespace session {

ArmResult arm(const Program& program) {
    saveWhenClosed(true);  // results still waiting from the previous training
    pending.tracking = false;
    strlcpy(platform.name, program.name, sizeof(platform.name));
    ArmResult r = instance().arm(program);
    if (r.ok()) {
        pending.tracking = true;
        pending.session = logger::sessionOpen() ? logger::sessionNumber() : -1;
        pending.when = rtclock::valid() ? (int64_t)time(nullptr) : 0;
        strlcpy(pending.name, program.name, sizeof(pending.name));
    }
    return r;
}
void cancel() { instance().cancel(); }
bool active() { return instance().active(); }
bool ownsSession() { return instance().ownsSession(); }
bool finished() { return instance().finished(); }
void dismiss() {
    saveWhenClosed(true);
    instance().dismiss();
}
View view() { return instance().view(); }
const Controller& controller() { return instance().controller(); }

void update() {
    instance().update();
    saveWhenClosed(false);
}
void onCatch(int64_t catchUs) { instance().onCatch(catchUs); }
void beforeStop(int64_t nowUs) { instance().beforeStop(nowUs); }
bool blocksStart() { return instance().blocksStart(); }
bool blocksLap() { return instance().blocksLap(); }

}  // namespace session

}  // namespace training
