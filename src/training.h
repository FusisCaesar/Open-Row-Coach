#pragma once

#include <stddef.h>
#include <stdint.h>

#include "training_types.h"

// Runtime controller of a Training session: lead-in countdown, hands-free transitions between
// work, recovery, repeats and groups, and the score of every effort. Plain C++ with no Arduino,
// storage or clock, so the same code runs on the Tab5 and in the host tests. It never reads a
// sensor itself; the caller feeds it three kinds of input, all on one monotonic clock (us):
//
//   onCatch(t, s)  an accepted hull catch, at its catch time, with the sensors at that moment.
//                  Catches may arrive in a batch (queued by the IMU task); each is applied in
//                  order and time-based changes before it happen first.
//   tick(t, s)     time passing with fresh sensors, independent of screen redraws.
//   cancel(t)      early stop.
//
// A stroke runs from one catch to the next. The sixth catch of a five-stroke lead-in starts the
// first effort and is that effort's first catch. The catch that finishes a stroke effort is
// also the first catch of the next effort when no recovery separates them, so no catch is
// counted twice. An effort that starts on a clock event (the end of a recovery, a metres or
// seconds target reached) counts its first catch afterwards. Lead-in strokes and recovery
// never feed an effort's score.
//
// Distance is metres of valid GPS progress. The caller passes the running GPS distance; the
// controller only credits increases between two valid readings, so progress freezes while the
// fix is lost and the jump at reacquisition is dropped. Time and stroke efforts carry on.
// Readings are held between updates: HR is held, distance is spread evenly over the interval,
// and an interval longer than SENSOR_STALE_US counts as an outage for both. Anything that
// would span a phase boundary is cut at the boundary, so no stroke sample or second of HR
// belongs to two efforts, and a stroke sample touching an outage is dropped.
//
// A clock event (a seconds effort or recovery ending, a metres target reached) is applied at
// its exact time before any catch at or after it, so a catch exactly on the boundary belongs to
// what follows. Input must be in time order; a time older than the last one is applied at the
// last one. Once done() the controller ignores input, and the caller stops the recording.
// The controller holds all results (about 30 kB), so keep it in static storage on the device.
namespace training {

constexpr int64_t SENSOR_STALE_US = 5000000;
constexpr double MIN_STROKE_S = 0.5;   // shorter or longer catch-to-catch intervals give no sample
constexpr double MAX_STROKE_S = 10.0;  // (a missed or doubled catch), but the stroke still counts

enum class Phase : uint8_t { Idle = 0, LeadIn, Work, Recovery, Done };
enum class Outcome : uint8_t { None = 0, Completed, Cancelled };

// Which readings the caller has right now. distanceM is the running valid GPS distance.
struct Sensors {
    bool gpsValid = false;
    double distanceM = 0;
    bool hrValid = false;
    uint16_t hr = 0;  // bpm, ignored unless hrValid and above zero
};

enum class Status : uint8_t {
    NotRun = 0,    // never started (cancelled before it, or the program ended early)
    Complete,      // reached its length
    Incomplete,    // cancelled part way; the figures cover what was done
};

// Score of one goal. Units follow the metric: tenths for split (s/500 m), rate and metres per
// stroke, whole bpm for heart rate.
struct GoalResult {
    Metric metric = Metric::None;
    int16_t lo = 0;
    int16_t hi = 0;
    bool available = false;  // false: no valid sample, so no average or percentage
    int16_t average = 0;
    uint32_t samples = 0;    // valid strokes, or valid seconds for heart rate
    uint8_t percentInRange = 0;
};

struct EffortResult {
    Status status = Status::NotRun;
    PlannedEffort plan;
    LengthType type = LengthType::None;
    uint32_t length = 0;
    int64_t startUs = 0;
    int64_t endUs = 0;

    double seconds = 0;    // effort time
    double metres = 0;     // valid GPS progress; below the true distance when gpsGapS > 0
    uint16_t strokes = 0;  // full strokes (catch to catch)
    uint16_t validStrokes = 0;  // strokes that gave a rate sample
    double gpsGapS = 0;    // seconds without a usable GPS reading
    double hrGapS = 0;     // seconds without a usable HR reading
    double hrSeconds = 0;  // seconds with one

    // Whole-effort figures; 0 where unavailable.
    float avgSplitS = 0;   // s per 500 m: valid-GPS seconds over metres, not a mean of splits
    float avgRate = 0;     // spm
    float avgMetresPerStroke = 0;
    float avgHr = 0;       // bpm

    GoalResult primary;
    GoalResult secondary;
};

struct Totals {
    double seconds = 0;  // since arming, lead-in and recovery included
    double metres = 0;   // valid GPS progress over the whole session
    uint32_t strokes = 0;  // every accepted catch since arming
    // Work only, summed over the efforts begun so far.
    double workSeconds = 0;
    double workMetres = 0;
    uint32_t workStrokes = 0;
};

struct View {
    Phase phase = Phase::Idle;
    Outcome outcome = Outcome::None;
    int effort = -1;       // index of the current (or, in recovery, the next) effort
    int efforts = 0;
    int countdown = 0;     // lead-in: 5..1 shown while waiting, 0 = GO NEXT
    // Current effort, in the unit of its length type; -1 outside work.
    double remaining = -1;
    double effortSeconds = 0;
    double effortMetres = 0;
    int strokesStarted = 0;  // catches seen in this effort
    int strokesDone = 0;     // full strokes
    double recoveryLeftS = 0;
    bool gpsLost = false;
    bool hrLost = false;
    int lastResult = -1;       // index of the latest finished effort, -1 none
    int64_t lastResultEndUs = 0;
    Totals totals;
};

class Controller {
public:
    Controller();

    // Validates and expands the program, then waits in the lead-in. Returns the reason when it
    // cannot run (nothing is armed then).
    Err arm(const Program& program, int64_t nowUs, const Sensors& s);

    void tick(int64_t nowUs, const Sensors& s);
    void onCatch(int64_t catchUs, const Sensors& s);
    // Early stop. The effort under way is kept as Incomplete, later ones as NotRun.
    void cancel(int64_t nowUs);
    void reset();

    Phase phase() const { return phase_; }
    Outcome outcome() const { return outcome_; }
    bool active() const { return phase_ == Phase::LeadIn || phase_ == Phase::Work || phase_ == Phase::Recovery; }
    bool done() const { return phase_ == Phase::Done; }
    int64_t doneUs() const { return doneUs_; }  // when the session ended; valid once done()

    int effortCount() const { return count_; }
    int currentEffort() const { return phase_ == Phase::Idle ? -1 : idx_; }
    const PlannedEffort* planned(int i) const { return i >= 0 && i < count_ ? &plan_[i] : nullptr; }
    const Exercise* exercise(int i) const { return i >= 0 && i < count_ ? &program_.steps[plan_[i].step].exercise : nullptr; }
    const EffortResult* result(int i) const { return i >= 0 && i < count_ ? &results_[i] : nullptr; }
    int scoredEfforts() const;  // Complete efforts

    int leadIn() const { return program_.leadIn; }
    View view(int64_t nowUs) const;
    const Totals& totals() const { return totals_; }

private:
    struct Live {
        int64_t startUs = 0;
        int64_t lastCatchUs = 0;
        uint16_t catches = 0;
        uint16_t strokes = 0;
        uint16_t validStrokes = 0;
        double progressM = 0;
        double strokeM = 0;
        bool strokeBad = false;
        double gpsS = 0, gpsGapS = 0, hrS = 0, hrGapS = 0, hrSum = 0;
        double rateT = 0;
        uint32_t mpsN = 0;
        double mpsSum = 0;
        double goalN[2] = {0, 0};
        double goalIn[2] = {0, 0};
    };

    void advance(int64_t t, const Sensors& s);
    void integrate(int64_t a, int64_t b);
    void applySample(double interval);
    void registerCatch(int64_t t);
    void startEffort(int64_t t);
    void endEffort(int64_t t, Status status);
    void afterEffort(int64_t t);
    void finish(int64_t t, Outcome outcome);
    void fillGoal(GoalResult& out, const Goal& g, int slot, const EffortResult& r) const;
    bool nextEvent(int64_t a, int64_t limit, int64_t& at) const;

    Program program_;
    PlannedEffort plan_[MAX_EFFORTS];
    EffortResult results_[MAX_EFFORTS];
    int count_ = 0;
    int idx_ = 0;
    Phase phase_ = Phase::Idle;
    Outcome outcome_ = Outcome::None;
    int leadCatches_ = 0;
    int64_t armUs_ = 0;
    int64_t lastT_ = 0;
    int64_t recoveryEndUs_ = 0;
    int64_t doneUs_ = 0;
    int lastResult_ = -1;
    Sensors last_;
    Totals totals_;
    Live live_;

    // Held readings for the interval being integrated.
    bool gpsOk_ = false;
    double rateMPerUs_ = 0;
    bool hrOk_ = false;
    uint16_t hrHeld_ = 0;
};

}  // namespace training
