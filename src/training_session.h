#pragma once

#include <stddef.h>
#include <stdint.h>

#include "training.h"

// Training's one standalone recording session: arms a program, owns the recording while the
// program runs, feeds the controller (training.h) and turns its phases into laps.
//
// What it does, in the order a rower sees it:
//   arm(program)   validates, then starts the recording and the lead-in. A refused start leaves
//                  nothing behind (no recording, no armed controller).
//   catches        metrics::onStroke() hands each accepted hull catch to onCatch(). That only
//                  queues the catch; update() applies the queue, so the stroke callback never
//                  stops the recording.
//   update()       called from loop() right after metrics::update(), whatever the screen shows:
//                  applies queued catches, ticks the controller with the monotonic clock, GPS
//                  distance and heart rate, and closes a lap at every change of phase or effort.
//   finish         when the controller is done, update() writes the summary and calls
//                  metrics::stop() once. metrics::stop() closes the final lap itself, so there is
//                  exactly one: lead-in, each work effort and each recovery is its own lap, and
//                  the last one is closed by the stop.
//   cancel()       early stop (the confirmed Stop). The effort under way stays Incomplete, later
//                  ones NotRun, and the recording is stopped and kept. A stop that comes from
//                  elsewhere (Shelly button, shutdown) is picked up through beforeStop().
//
// While a training is active the recording is owned here: blocksStart() and blocksLap() tell
// metrics::start() and metrics::lap() to ignore manual starts and laps, and the Home race
// start refuses (ownsSession()). Existing CSV files are unchanged; the phase and goal of every
// lap go in the session's info file as `training_lap_<n>` and `training_goal_<n>` lines
// (n is the lap number in laps.csv), and `kind,training` marks the session.
//
// Results stay readable (controller().result(i)) after the stop until dismiss() or the next
// arm(). Nothing here reads a screen or draws.
namespace training {

enum class Refusal : uint8_t {
    None = 0,
    Invalid,  // the program cannot run; ArmResult::err says why
    Busy,     // a recording, race or training is already running
    Blocked,  // the recording would not start (for instance an oar installation is running)
};

struct ArmResult {
    Err err = Err::Ok;  // the program's problem when refusal == Invalid
    Refusal refusal = Refusal::None;
    bool ok() const { return refusal == Refusal::None; }
};

// Everything the session needs from the device, so the host tests can script it.
class Platform {
public:
    virtual ~Platform() = default;
    virtual int64_t nowUs() = 0;        // monotonic, the clock of the catch times
    virtual Sensors sensors() = 0;      // GPS distance and validity, heart rate
    virtual bool recording() = 0;       // a recording is running
    virtual bool startRecording() = 0;  // true when it is running afterwards
    virtual void stopRecording() = 0;   // closes the final lap
    virtual void lap() = 0;             // closes the open lap, opens the next one
    virtual int lapNumber() = 0;        // number of the open lap, from 1
    virtual void note(const char* key, const char* value) = 0;  // line in the info file
};

class Session {
public:
    explicit Session(Platform& platform) : p_(platform) {}

    ArmResult arm(const Program& program);
    void cancel();
    void update();
    void onCatch(int64_t catchUs);
    void beforeStop(int64_t nowUs);

    bool active() const { return ctl_.active(); }
    bool ownsSession() const { return ctl_.active(); }
    bool finished() const { return ctl_.done(); }
    void dismiss();
    View view() const { return ctl_.view(p_.nowUs()); }
    const Controller& controller() const { return ctl_; }

    bool blocksStart() const { return ctl_.active() && !own_; }
    bool blocksLap() const { return ctl_.active() && !own_; }

    // How many catches wait for update(); for tests.
    int queued() const { return queued_; }

private:
    static constexpr int QUEUE = 16;
    struct Catch {
        int64_t us = 0;
        Sensors s;
    };

    void advance(int64_t now);
    void drain();
    void syncLaps();
    void noteLap();
    void end(int64_t now);
    void conclude();

    Platform& p_;
    Controller ctl_;
    Catch queue_[QUEUE];
    int head_ = 0;
    int queued_ = 0;
    int64_t armUs_ = 0;
    Phase lapPhase_ = Phase::Idle;
    int lapEffort_ = -1;
    bool own_ = false;         // the session itself is calling the platform
    bool stopping_ = false;    // the session is stopping the recording
};

// The device's session: Tab5 clock, GPS, heart rate and metrics recording. This is the API for
// the screens and the main loop.
namespace session {

// Arms a program and starts the recording. Check ok(); on a refusal nothing runs.
ArmResult arm(const Program& program);
// Early stop of a running training (confirmed Stop). Stops and keeps the recording.
void cancel();
// True from a successful arm() until the recording has been stopped (lead-in, work, recovery).
bool active();
// Training owns the recording: the Home screen must not start, stop, lap or race.
bool ownsSession();
// The program ended (completed or cancelled) and its results are readable.
bool finished();
// Forgets the results of a finished training.
void dismiss();
View view();
const Controller& controller();  // result(i), planned(i), exercise(i), outcome(), totals()

// Firmware hooks, not for the screens.
void update();                         // loop(), after metrics::update()
void onCatch(int64_t catchUs);         // metrics::onStroke(), accepted hull catch
void beforeStop(int64_t nowUs);        // metrics::stop(), before it closes the final lap
bool blocksStart();                    // metrics::start()
bool blocksLap();                      // metrics::lap()

}  // namespace session

}  // namespace training
