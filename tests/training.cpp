// Host test of the Training controller. No Arduino, GPS or display needed:
//   g++ -std=c++17 -Wall -Wextra -o training_test tests/training.cpp src/training.cpp && ./training_test
// Every input is scripted on a fake clock, so the run is deterministic.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <memory>
#include <vector>

#include "../src/training.h"

using namespace training;

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            printf("FAIL %s:%d  %s  (in %s)\n", __FILE__, __LINE__, #cond, currentTest); \
        }                                                                    \
    } while (0)

static const char* currentTest = "";
static bool near(double a, double b, double tol = 0.01) { return fabs(a - b) <= tol; }

constexpr int64_t SEC = 1000000;
constexpr int64_t STEP = 100000;  // the rig ticks every 100 ms

static Exercise ex(LengthType type, uint32_t length, Metric m = Metric::Split500, int16_t lo = 600,
                   int16_t hi = 3600, Metric m2 = Metric::None, int16_t lo2 = 0, int16_t hi2 = 0) {
    Exercise e;
    setName(e.name, "Test");
    e.type = type;
    e.length = length;
    e.primary = {m, lo, hi};
    e.secondary = {m2, lo2, hi2};
    return e;
}

static Program prog(std::initializer_list<Exercise> list, int leadIn = 5) {
    Program p;
    setName(p.name, "Prog");
    p.leadIn = (uint8_t)leadIn;
    for (const Exercise& e : list) {
        p.steps[p.stepCount].exercise = e;
        p.stepCount++;
    }
    return p;
}

// A boat that rows at a set speed with a catch every `stroke` steps. Truth keeps moving when
// the GPS is lost; the reported distance includes that jump at reacquisition.
struct Rig {
    std::unique_ptr<Controller> c{new Controller()};
    int64_t t = 0;
    double truth = 0;
    double speed = 4.0;
    std::vector<double> pattern;  // speed after catch n = pattern[n % size], when not empty
    bool gps = true;
    bool hrOn = true;
    uint16_t hrBpm = 150;
    int strokeSteps = 25;  // 2.5 s: 24 spm
    int sinceCatch = 0;
    int catchNo = 0;
    int catches = 0;

    Sensors sensors() const {
        Sensors s;
        s.gpsValid = gps;
        s.distanceM = truth;
        s.hrValid = hrOn;
        s.hr = hrBpm;
        return s;
    }
    Err arm(const Program& p) { return c->arm(p, t, sensors()); }
    void step(bool withCatches = true) {
        t += STEP;
        truth += speed * 0.1;
        c->tick(t, sensors());
        if (withCatches && ++sinceCatch >= strokeSteps) {
            sinceCatch = 0;
            c->onCatch(t, sensors());
            catches++;
            catchNo++;
            if (!pattern.empty()) speed = pattern[catchNo % pattern.size()];
        }
    }
    void run(double seconds) {
        int n = (int)lround(seconds * 10);
        for (int i = 0; i < n; i++) step();
    }
    bool runUntil(Phase ph, double maxSeconds) {
        for (int i = 0; i < (int)(maxSeconds * 10); i++) {
            if (c->phase() == ph) return true;
            step();
        }
        return c->phase() == ph;
    }
    bool runUntilDone(double maxSeconds) { return runUntil(Phase::Done, maxSeconds); }
};

static void countdownBoundaries() {
    currentTest = "countdownBoundaries";
    for (int lead : {3, 5, 10}) {
        Controller c;
        Sensors s;
        CHECK(c.arm(prog({ex(LengthType::Strokes, 4)}, lead), 0, s) == Err::Ok);
        CHECK(c.phase() == Phase::LeadIn);
        // Waiting shows the full number; each catch counts one down; GO NEXT is zero.
        CHECK(c.view(0).countdown == lead);
        int64_t t = 0;
        for (int k = 1; k <= lead; k++) {
            t += 2 * SEC;
            c.tick(t - SEC, s);
            CHECK(c.view(t).countdown == lead - (k - 1));
            c.onCatch(t, s);
            CHECK(c.phase() == Phase::LeadIn);
            CHECK(c.view(t).countdown == lead - k);
        }
        CHECK(c.view(t).countdown == 0);  // GO NEXT
        // Time alone never ends the lead-in.
        for (int k = 1; k <= 600; k++) c.tick(t + k * SEC, s);
        CHECK(c.phase() == Phase::LeadIn);
        t += 601 * SEC;
        c.onCatch(t, s);  // catch lead+1 starts work and is stroke one
        CHECK(c.phase() == Phase::Work);
        CHECK(c.view(t).strokesStarted == 1 && c.view(t).strokesDone == 0);
        CHECK(c.result(0)->startUs == t);
        CHECK(c.totals().strokes == (uint32_t)lead + 1);
        CHECK(c.totals().workStrokes == 0);
    }
}

static void leadInNeverScores() {
    currentTest = "leadInNeverScores";
    Rig r;
    CHECK(r.arm(prog({ex(LengthType::Strokes, 3, Metric::Rate, 100, 600)}, 5)) == Err::Ok);
    CHECK(r.runUntilDone(60));
    const EffortResult& e = *r.c->result(0);
    CHECK(e.status == Status::Complete);
    CHECK(e.strokes == 3);        // exactly the work strokes
    CHECK(e.startUs == 15 * SEC); // sixth catch, 2.5 s apart
    CHECK(near((double)(e.endUs - e.startUs) / SEC, 7.5));
    CHECK(r.c->totals().strokes == 9);  // five lead-in, stroke one, three more
    CHECK(r.c->totals().workStrokes == 3);
    CHECK(near(e.avgRate, 24.0, 0.01));
}

static void queuedCatches() {
    currentTest = "queuedCatches";
    Controller c;
    Sensors s;
    // A batch drained from the IMU queue with no tick in between.
    Program p = prog({ex(LengthType::Seconds, 5), ex(LengthType::Seconds, 5)}, 3);
    p.steps[0].afterS = 3;
    CHECK(c.arm(p, 0, s) == Err::Ok);
    for (int k = 1; k <= 3; k++) c.onCatch(k * SEC, s);
    CHECK(c.phase() == Phase::LeadIn);
    c.onCatch(4 * SEC, s);
    CHECK(c.phase() == Phase::Work);
    c.onCatch(6500000, s);
    // 9.0 s is exactly the end of effort one: that catch belongs to the recovery.
    c.onCatch(9 * SEC, s);
    CHECK(c.phase() == Phase::Recovery);
    c.onCatch(11500000, s);
    // 12.0 s ended the recovery; this catch is the first of effort two.
    c.onCatch(14500000, s);
    CHECK(c.phase() == Phase::Work);
    CHECK(c.view(14500000).strokesStarted == 1);
    CHECK(c.result(0)->status == Status::Complete);
    CHECK(c.result(0)->strokes == 1);  // 4.0 -> 6.5; the stroke still open at 9.0 is not counted
    CHECK(c.result(0)->endUs == 9 * SEC);
    CHECK(c.result(1)->startUs == 12 * SEC);
    CHECK(c.totals().strokes == 8);
    c.onCatch(17 * SEC, s);  // effort two ends at 17.0
    CHECK(c.done() && c.outcome() == Outcome::Completed);
    CHECK(c.doneUs() == 17 * SEC);
    CHECK(c.scoredEfforts() == 2);
}

static void timeGoingBackwards() {
    currentTest = "timeGoingBackwards";
    Controller c;
    Sensors s;
    CHECK(c.arm(prog({ex(LengthType::Strokes, 3)}, 3), 10 * SEC, s) == Err::Ok);
    c.tick(20 * SEC, s);
    c.onCatch(19 * SEC, s);  // older than the last tick: applied at 20 s
    CHECK(c.view(20 * SEC).countdown == 2);
    c.onCatch(5 * SEC, s);
    CHECK(c.view(20 * SEC).countdown == 1);
    c.onCatch(21 * SEC, s);
    c.onCatch(22 * SEC, s);  // starts work
    CHECK(c.phase() == Phase::Work);
    c.onCatch(22 * SEC, s);  // same instant: a stroke, but no sample
    CHECK(c.view(22 * SEC).strokesDone == 1);
    CHECK(c.result(0)->validStrokes == 0);
}

static void lengthTypes() {
    currentTest = "lengthTypes";
    {  // metres: ends at the line, exact distance, time from speed
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Metres, 100)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(120));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.status == Status::Complete && near(e.metres, 100, 1e-6));
        CHECK(near(e.seconds, 25.0, 0.02));
        CHECK(near(e.avgSplitS, 125.0, 0.2));
        CHECK(e.endUs - e.startUs > 24 * SEC);
    }
    {  // metres: the end falls inside one tick, interpolated
        Controller c;
        Sensors s;
        s.gpsValid = true;
        s.distanceM = 100;
        CHECK(c.arm(prog({ex(LengthType::Metres, 30), ex(LengthType::Metres, 30)}, 3), 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        CHECK(c.phase() == Phase::Work);
        s.distanceM = 110;  // 10 m per second
        c.tick(5 * SEC, s);
        s.distanceM = 140;  // crosses 30 m at 7.0 s in one big step
        c.tick(8 * SEC, s);
        CHECK(near((double)c.result(0)->endUs / SEC, 7.0, 1e-3));
        CHECK(c.currentEffort() == 1 && c.phase() == Phase::Work);
        s.distanceM = 180;
        c.tick(12 * SEC, s);
        // The part of the big step after the line counts towards the next effort.
        CHECK(c.done() && near((double)c.doneUs() / SEC, 10.0, 1e-3));
        CHECK(near(c.totals().metres, 60, 1e-6) && near(c.totals().workMetres, 60, 1e-6));
    }
    {  // strokes: N full strokes need N + 1 catches
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Strokes, 20)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(200));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.strokes == 20 && e.validStrokes == 20);
        CHECK(near((double)(e.endUs - e.startUs) / SEC, 50.0));
        CHECK(r.catches == 3 + 1 + 20);
    }
    {  // seconds: exact length, even when ticks are sparse
        Controller c;
        Sensors s;
        CHECK(c.arm(prog({ex(LengthType::Seconds, 90)}, 3), 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        c.tick(80 * SEC, s);
        CHECK(c.phase() == Phase::Work);
        CHECK(near(c.view(80 * SEC).remaining, 14.0));
        c.tick(500 * SEC, s);
        CHECK(c.done() && c.doneUs() == 94 * SEC);
        CHECK(near(c.result(0)->seconds, 90.0, 1e-9));
    }
}

static void repeatsAndGroups() {
    currentTest = "repeatsAndGroups";
    Program p = prog({ex(LengthType::Seconds, 10), ex(LengthType::Seconds, 20), ex(LengthType::Seconds, 30)}, 3);
    p.steps[0].repeats = 2;
    p.steps[0].betweenRepeatsS = 7;
    p.steps[0].afterS = 11;
    CHECK(groupSteps(p, 1, 2, 2));
    p.groups[0].betweenRepeatsS = 13;
    p.groups[0].afterS = 0;
    p.steps[1].afterS = 5;
    CHECK(validateProgram(p) == Err::Ok);

    Controller c;
    Sensors s;
    CHECK(c.arm(p, 0, s) == Err::Ok);
    CHECK(c.effortCount() == 6);
    for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
    int64_t t0 = 4 * SEC;
    // 10 | 7 | 10 | 11 | 20 | 5 | 30 | 13 | 20 | 5 | 30
    const int64_t w[][2] = {{0, 10}, {17, 27}, {38, 58}, {63, 93}, {106, 126}, {131, 161}};
    CHECK(c.planned(2)->step == 1 && c.planned(2)->groupRepeat == 1);
    CHECK(c.planned(3)->step == 2 && c.planned(3)->groupRepeat == 1);
    CHECK(c.planned(3)->recovery == Recovery::BetweenRepeats && c.planned(3)->recoveryS == 13);
    CHECK(c.planned(4)->step == 1 && c.planned(4)->groupRepeat == 2);
    CHECK(c.planned(0)->recovery == Recovery::BetweenRepeats && c.planned(0)->recoveryS == 7);
    CHECK(c.planned(1)->recovery == Recovery::BeforeNextStep && c.planned(1)->recoveryS == 11);
    CHECK(c.planned(2)->recovery == Recovery::BeforeNextStep && c.planned(2)->recoveryS == 5);
    CHECK(c.planned(5)->recovery == Recovery::None && c.planned(5)->groupRepeat == 2);
    c.tick(t0 + 1000 * SEC, s);
    CHECK(c.done());
    CHECK(c.scoredEfforts() == 6);
    for (int i = 0; i < 6; i++) {
        CHECK(c.result(i)->startUs == t0 + w[i][0] * SEC);
        CHECK(c.result(i)->endUs == t0 + w[i][1] * SEC);
    }
    CHECK(c.doneUs() == t0 + 161 * SEC);  // no recovery after the final effort
}

static void zeroRestSwitchesAtOnce() {
    currentTest = "zeroRestSwitchesAtOnce";
    {  // stroke to stroke: the closing catch is also the next effort's first catch
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Strokes, 4), ex(LengthType::Strokes, 4)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        const EffortResult& a = *r.c->result(0);
        const EffortResult& b = *r.c->result(1);
        CHECK(a.endUs == b.startUs);
        CHECK(a.strokes == 4 && b.strokes == 4);
        CHECK(r.catches == 3 + 1 + 4 + 4);  // 3 lead-in, effort one 1..5, effort two 5..9
        CHECK(r.c->totals().workStrokes == 8);
    }
    {  // seconds to strokes: the new effort starts on the clock and counts its first catch later
        Controller c;
        Sensors s;
        CHECK(c.arm(prog({ex(LengthType::Seconds, 10), ex(LengthType::Strokes, 2)}, 3), 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        c.tick(14 * SEC, s);
        CHECK(c.currentEffort() == 1 && c.phase() == Phase::Work);
        CHECK(c.result(1)->startUs == 14 * SEC);
        CHECK(c.view(14 * SEC).strokesStarted == 0);
        c.onCatch(15 * SEC, s);
        c.onCatch(17 * SEC, s);
        c.onCatch(19 * SEC, s);
        CHECK(c.done() && c.result(1)->strokes == 2);
        // The one-line summary of the previous effort is still available when switching.
        CHECK(c.view(20 * SEC).lastResult == 1);
    }
    {  // metres to metres switches at the line
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Metres, 40), ex(LengthType::Metres, 40)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        CHECK(r.c->result(0)->endUs == r.c->result(1)->startUs);
        CHECK(near(r.c->result(1)->metres, 40, 1e-6));
        CHECK(near(r.c->totals().workMetres, 80, 1e-6));
    }
}

static void goalScoring() {
    currentTest = "goalScoring";
    {  // split and rate; speed alternates 4 and 5 m/s so the mean of splits is not the average
        Rig r;
        r.pattern = {5.0, 4.0};  // speed after each catch, alternating by stroke
        CHECK(r.arm(prog({ex(LengthType::Strokes, 8, Metric::Split500, 1100, 1300, Metric::Rate, 235, 245)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.validStrokes == 8);
        CHECK(e.primary.available && e.primary.samples == 8);
        CHECK(e.primary.percentInRange == 50);  // 1250 in range, 1000 out
        CHECK(e.secondary.available && e.secondary.percentInRange == 100);
        CHECK(e.secondary.average == 240);
        // 4 strokes at 10 m and 4 at 12.5 m over 20 s: 500 * 20 / 90 = 111.1 s, not 112.5 s.
        CHECK(near(e.avgSplitS, 111.11, 0.05));
        CHECK(e.primary.average == 1111);
        CHECK(near(e.avgMetresPerStroke, 11.25, 0.01));
    }
    {  // metres per stroke
        Rig r;
        r.speed = 4.0;  // 10 m per stroke
        CHECK(r.arm(prog({ex(LengthType::Strokes, 6, Metric::MetresPerStroke, 95, 105)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.primary.available && e.primary.percentInRange == 100 && e.primary.average == 100);
    }
    {  // heart rate is scored in valid seconds
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Seconds, 10, Metric::HeartRate, 140, 160)}, 3)) == Err::Ok);
        r.run(7.5);  // three lead-in catches and the fourth starts work at 10 s
        r.hrBpm = 150;
        CHECK(r.runUntil(Phase::Work, 20));
        CHECK(r.c->phase() == Phase::Work);
        r.run(6.0);
        r.hrBpm = 170;
        CHECK(r.runUntilDone(60));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.primary.available);
        CHECK(near(e.hrSeconds, 10.0, 0.15));
        CHECK(e.primary.percentInRange >= 58 && e.primary.percentInRange <= 62);
        CHECK(near(e.avgHr, 158.0, 1.5));
    }
    {  // a goal that no valid sample reached is unavailable, not zero
        Rig r;
        r.gps = false;
        CHECK(r.arm(prog({ex(LengthType::Seconds, 20, Metric::Split500, 1100, 1300, Metric::Rate, 200, 300)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        const EffortResult& e = *r.c->result(0);
        CHECK(!e.primary.available && e.avgSplitS == 0 && e.metres == 0);
        CHECK(e.secondary.available && e.secondary.percentInRange == 100);
        CHECK(near(e.gpsGapS, 20.0, 0.01));
    }
    {  // out of range readings count against the percentage
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Strokes, 10, Metric::Rate, 300, 320)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        CHECK(r.c->result(0)->primary.percentInRange == 0 && r.c->result(0)->primary.available);
    }
}

static void gpsLoss() {
    currentTest = "gpsLoss";
    {  // metres freeze during the loss and the reacquisition jump is discarded
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Metres, 200, Metric::Split500, 1000, 1500)}, 3)) == Err::Ok);
        CHECK(r.runUntil(Phase::Work, 30));
        r.run(10);  // 40 m
        View before = r.c->view(r.t);
        CHECK(near(before.effortMetres, 40, 0.5));
        r.gps = false;
        r.run(20);  // the boat moves 80 m unseen
        View lost = r.c->view(r.t);
        CHECK(lost.gpsLost);
        CHECK(near(lost.effortMetres, before.effortMetres, 0.5));
        CHECK(lost.phase == Phase::Work);
        r.gps = true;
        r.run(1);
        View back = r.c->view(r.t);
        CHECK(!back.gpsLost);
        CHECK(back.effortMetres - lost.effortMetres < 4.5);  // 1 s of movement, not the 80 m jump
        CHECK(r.runUntilDone(200));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.status == Status::Complete && near(e.metres, 200, 1e-6));
        CHECK(near(e.gpsGapS, 20.2, 0.2));
        // Valid seconds only: the split is the speed while the fix was good.
        CHECK(near(e.avgSplitS, 125.0, 0.5));
        CHECK(e.seconds > 70.0);
    }
    {  // stroke efforts keep counting; strokes touching the gap give no split sample
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Strokes, 20, Metric::Split500, 1000, 1500, Metric::Rate, 200, 300)}, 3)) == Err::Ok);
        CHECK(r.runUntil(Phase::Work, 30));
        r.run(12.5);
        r.gps = false;
        r.run(6.0);
        r.gps = true;
        CHECK(r.runUntilDone(200));
        const EffortResult& e = *r.c->result(0);
        CHECK(e.status == Status::Complete && e.strokes == 20);
        CHECK(e.secondary.samples == 20);  // rate does not need GPS
        CHECK(e.primary.samples >= 16 && e.primary.samples <= 18);
        CHECK(e.primary.percentInRange == 100);  // the strokes that were kept are fine
        CHECK(near(e.gpsGapS, 6.1, 0.2));
        CHECK(e.metres < 50 * 4.0 - 20);
    }
    {  // time effort carries on with no GPS at all
        Rig r;
        r.gps = false;
        CHECK(r.arm(prog({ex(LengthType::Seconds, 30)}, 3)) == Err::Ok);
        CHECK(r.runUntilDone(100));
        CHECK(r.c->result(0)->status == Status::Complete && r.c->result(0)->metres == 0);
        CHECK(r.c->totals().metres == 0);
    }
    {  // a metres effort waits for GPS and can still be cancelled
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Metres, 100)}, 3)) == Err::Ok);
        CHECK(r.runUntil(Phase::Work, 30));
        r.gps = false;
        r.run(60);
        CHECK(r.c->phase() == Phase::Work);
        r.c->cancel(r.t);
        CHECK(r.c->result(0)->status == Status::Incomplete && r.c->outcome() == Outcome::Cancelled);
    }
}

static void hrGapsAndStaleSensors() {
    currentTest = "hrGapsAndStaleSensors";
    {
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Seconds, 20, Metric::HeartRate, 140, 160)}, 3)) == Err::Ok);
        CHECK(r.runUntil(Phase::Work, 30));
        r.run(5);
        r.hrOn = false;
        r.hrBpm = 0;
        r.run(5);
        r.hrOn = true;
        r.hrBpm = 150;
        CHECK(r.runUntilDone(60));
        const EffortResult& e = *r.c->result(0);
        CHECK(near(e.hrGapS, 5.0, 0.15) && near(e.hrSeconds, 15.0, 0.15));
        CHECK(e.primary.percentInRange == 100);
    }
    {  // a stretch with no updates at all counts as an outage for HR and distance
        Controller c;
        Sensors s;
        s.gpsValid = true;
        s.hrValid = true;
        s.hr = 150;
        CHECK(c.arm(prog({ex(LengthType::Seconds, 60, Metric::HeartRate, 140, 160)}, 3), 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        for (int k = 5; k <= 14; k++) {
            s.distanceM = (k - 4) * 4.0;
            c.tick(k * SEC, s);
        }
        double metres = c.view(14 * SEC).effortMetres;
        s.distanceM += 500;  // reappears 30 s later, far away
        c.tick(44 * SEC, s);
        CHECK(near(c.view(44 * SEC).effortMetres, metres, 1e-6));
        for (int k = 45; k <= 64; k++) c.tick(k * SEC, s);
        CHECK(c.done());
        const EffortResult& e = *c.result(0);
        CHECK(near(e.hrGapS, 30.0, 1e-6) && near(e.hrSeconds, 30.0, 1e-6));
        CHECK(near(e.gpsGapS, 30.0, 1e-6));
    }
}

static void phaseBoundariesCutReadings() {
    currentTest = "phaseBoundariesCutReadings";
    Controller c;
    Sensors s;
    Program p = prog({ex(LengthType::Seconds, 10, Metric::Rate, 100, 600), ex(LengthType::Seconds, 10, Metric::Rate, 100, 600)}, 3);
    p.steps[0].afterS = 5;
    CHECK(c.arm(p, 0, s) == Err::Ok);
    for (int k = 1; k <= 3; k++) c.onCatch(k * SEC, s);
    c.onCatch(4 * SEC, s);  // effort one starts
    c.onCatch(6500000, s);
    c.onCatch(9 * SEC, s);
    c.onCatch(11500000, s);
    c.onCatch(14 * SEC, s);  // exactly at the end: recovery
    CHECK(c.phase() == Phase::Recovery);
    CHECK(c.result(0)->strokes == 3 && c.result(0)->validStrokes == 3);
    c.onCatch(16500000, s);  // recovery
    c.onCatch(19 * SEC, s);  // exactly the end of recovery: first catch of effort two
    CHECK(c.phase() == Phase::Work && c.view(19 * SEC).strokesStarted == 1);
    c.onCatch(21500000, s);  // 19 -> 21.5 is a full stroke; 16.5 -> 19 was never counted
    c.cancel(24 * SEC);
    CHECK(c.result(1)->strokes == 1 && c.result(1)->validStrokes == 1);
    CHECK(c.result(1)->status == Status::Incomplete);
}

static void outageSpansPhaseBoundaries() {
    currentTest = "outageSpansPhaseBoundaries";
    {  // no update at all from mid effort one to mid effort two: both boundaries are inside the outage
        Controller c;
        Sensors s;
        s.gpsValid = true;
        s.hrValid = true;
        s.hr = 150;
        Program p = prog({ex(LengthType::Seconds, 10, Metric::HeartRate, 140, 160), ex(LengthType::Seconds, 10, Metric::HeartRate, 140, 160)}, 3);
        p.steps[0].afterS = 10;
        CHECK(c.arm(p, 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);  // effort one 4..14 s, recovery 14..24, effort two 24..34
        for (int k = 5; k <= 11; k++) {
            s.distanceM = (k - 4) * 4.0;
            c.tick(k * SEC, s);
        }
        s.distanceM += 400;  // far away when the readings come back
        c.tick(30 * SEC, s);
        CHECK(c.phase() == Phase::Work && c.currentEffort() == 1);
        const EffortResult& a = *c.result(0);
        CHECK(a.status == Status::Complete && near(a.seconds, 10.0, 1e-9));
        CHECK(near(a.metres, 28.0, 1e-6));  // only what was seen before the outage
        CHECK(near(a.gpsGapS, 3.0, 1e-6) && near(a.hrGapS, 3.0, 1e-6) && near(a.hrSeconds, 7.0, 1e-6));
        // The recovery and the start of effort two sit inside the same outage and belong to neither side.
        CHECK(near(c.view(30 * SEC).effortMetres, 0.0, 1e-6));
        for (int k = 31; k <= 34; k++) {
            s.distanceM += 4.0;
            c.tick(k * SEC, s);
        }
        CHECK(c.done());
        const EffortResult& b = *c.result(1);
        CHECK(near(b.seconds, 10.0, 1e-9) && near(b.metres, 16.0, 1e-6));
        CHECK(near(b.gpsGapS, 6.0, 1e-6) && near(b.hrGapS, 6.0, 1e-6) && near(b.hrSeconds, 4.0, 1e-6));
        CHECK(b.primary.available && b.primary.samples == 4 && b.primary.percentInRange == 100);
        CHECK(near(c.totals().metres, 28.0 + 16.0, 1e-6));
    }
    {  // GPS lost for a moment inside the last stroke of an effort that is followed at once by another
        Rig r;
        CHECK(r.arm(prog({ex(LengthType::Strokes, 4, Metric::Split500, 600, 3600, Metric::Rate, 100, 600),
                          ex(LengthType::Strokes, 4, Metric::Split500, 600, 3600, Metric::Rate, 100, 600)}, 3)) == Err::Ok);
        r.run(18.0);  // work began with the fourth catch at 10 s; the last stroke of effort one runs 17.5 to 20 s
        CHECK(r.c->currentEffort() == 0);
        r.gps = false;
        r.run(0.5);
        r.gps = true;
        CHECK(r.runUntilDone(100));
        const EffortResult& a = *r.c->result(0);
        const EffortResult& b = *r.c->result(1);
        CHECK(a.strokes == 4 && a.validStrokes == 4 && a.secondary.samples == 4);
        CHECK(a.primary.samples == 3);  // the stroke that touched the gap gives no split
        CHECK(b.strokes == 4 && b.primary.samples == 4 && b.secondary.samples == 4);
        CHECK(b.gpsGapS == 0 && a.gpsGapS > 0.5 && a.gpsGapS < 0.8);
        CHECK(a.endUs == b.startUs);
    }
}

static void cancellation() {
    currentTest = "cancellation";
    Program p = prog({ex(LengthType::Seconds, 30), ex(LengthType::Seconds, 30)}, 3);
    p.steps[0].afterS = 20;
    {  // in the lead-in: nothing ran
        Controller c;
        Sensors s;
        CHECK(c.arm(p, 0, s) == Err::Ok);
        c.onCatch(SEC, s);
        c.cancel(2 * SEC);
        CHECK(c.done() && c.outcome() == Outcome::Cancelled && c.doneUs() == 2 * SEC);
        CHECK(c.scoredEfforts() == 0 && c.result(0)->status == Status::NotRun && c.result(1)->status == Status::NotRun);
        c.onCatch(3 * SEC, s);
        c.tick(100 * SEC, s);
        CHECK(c.done() && c.doneUs() == 2 * SEC && c.totals().strokes == 1);
    }
    {  // during work: the partial effort is kept and flagged
        Controller c;
        Sensors s;
        CHECK(c.arm(p, 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        c.cancel(14 * SEC);
        CHECK(c.result(0)->status == Status::Incomplete && near(c.result(0)->seconds, 10.0));
        CHECK(c.result(1)->status == Status::NotRun && c.scoredEfforts() == 0);
        CHECK(near(c.totals().workSeconds, 10.0));
    }
    {  // during recovery: the effort before it is complete, the next never ran
        Controller c;
        Sensors s;
        CHECK(c.arm(p, 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        c.cancel(44 * SEC);
        CHECK(c.result(0)->status == Status::Complete && c.result(1)->status == Status::NotRun);
        CHECK(c.scoredEfforts() == 1 && c.outcome() == Outcome::Cancelled);
    }
    {  // cancelling after a clock event that already ended things changes nothing
        Controller c;
        Sensors s;
        Program q = prog({ex(LengthType::Seconds, 5)}, 3);
        CHECK(c.arm(q, 0, s) == Err::Ok);
        for (int k = 1; k <= 4; k++) c.onCatch(k * SEC, s);
        c.cancel(100 * SEC);
        CHECK(c.outcome() == Outcome::Completed && c.result(0)->status == Status::Complete);
    }
}

static void armRejectsBadPrograms() {
    currentTest = "armRejectsBadPrograms";
    Controller c;
    Sensors s;
    Program empty;
    setName(empty.name, "Empty");
    CHECK(c.arm(empty, 0, s) == Err::NoSteps && c.phase() == Phase::Idle);
    Program bad = prog({ex(LengthType::Seconds, 10)}, 4);
    CHECK(c.arm(bad, 0, s) == Err::BadLeadIn && c.phase() == Phase::Idle);
    Program ok = prog({ex(LengthType::Seconds, 10)}, 3);
    CHECK(c.arm(ok, 0, s) == Err::Ok && c.phase() == Phase::LeadIn);
    CHECK(c.arm(bad, 0, s) == Err::BadLeadIn && c.phase() == Phase::LeadIn);  // a refusal leaves the armed run alone
    c.reset();
    CHECK(c.phase() == Phase::Idle && c.currentEffort() == -1);
    // Idle controllers ignore input.
    c.onCatch(SEC, s);
    c.tick(2 * SEC, s);
    c.cancel(3 * SEC);
    CHECK(c.phase() == Phase::Idle && c.totals().strokes == 0);
}

static void exampleProgram() {
    currentTest = "exampleProgram";
    // 5 lead-in -> 3 x 500 m with 90 s between -> 2 min recovery -> 4 x (20 strokes hard + 10 strokes easy)
    Program p = prog({ex(LengthType::Metres, 500, Metric::Split500, 1200, 1300, Metric::Rate, 230, 250),
                      ex(LengthType::Strokes, 20, Metric::Rate, 230, 250, Metric::Split500, 1200, 1300),
                      ex(LengthType::Strokes, 10, Metric::Rate, 180, 220)},
                     5);
    p.steps[0].repeats = 3;
    p.steps[0].betweenRepeatsS = 90;
    p.steps[0].afterS = 120;
    CHECK(groupSteps(p, 1, 2, 4));
    CHECK(validateProgram(p) == Err::Ok);

    Rig r;
    CHECK(r.arm(p) == Err::Ok);
    CHECK(r.c->effortCount() == 11);
    CHECK(r.runUntilDone(2000));
    CHECK(r.c->outcome() == Outcome::Completed);
    CHECK(r.c->scoredEfforts() == 11);

    const double work0 = 15.0;  // sixth catch
    // 500 m at 4 m/s is 125 s; 90 s between; 125 s; 90 s; 125 s.
    double t = work0;
    for (int i = 0; i < 3; i++) {
        const EffortResult& e = *r.c->result(i);
        CHECK(e.status == Status::Complete && near(e.metres, 500, 1e-6));
        CHECK(near((double)e.startUs / SEC, t, 0.02));
        CHECK(near((double)e.endUs / SEC, t + 125.0, 0.05));
        CHECK(e.primary.available && e.primary.percentInRange == 100);
        CHECK(e.secondary.available && e.secondary.percentInRange == 100);
        t += 125.0 + (i < 2 ? 90.0 : 120.0);
    }
    // Strokes efforts begin on the clock after the 120 s recovery (catches every 2.5 s).
    CHECK(near((double)r.c->result(3)->startUs / SEC, t, 0.02));
    for (int g = 0; g < 4; g++) {
        const EffortResult& hard = *r.c->result(3 + 2 * g);
        const EffortResult& easy = *r.c->result(4 + 2 * g);
        CHECK(hard.type == LengthType::Strokes && hard.length == 20 && hard.strokes == 20);
        CHECK(easy.length == 10 && easy.strokes == 10);
        CHECK(hard.endUs == easy.startUs);  // measured, not timed rest: no gap, no double count
        CHECK(hard.plan.groupRepeat == g + 1 && easy.plan.groupRepeat == g + 1);
        CHECK(near((double)(hard.endUs - hard.startUs) / SEC, 50.0, 2.6));
        if (g > 0) CHECK(r.c->result(2 + 2 * g)->endUs == hard.startUs);  // previous easy ends where this starts
    }
    CHECK(r.c->totals().workStrokes >= 120);
    // Nothing is appended after the final effort.
    CHECK(r.c->doneUs() == r.c->result(10)->endUs);
    CHECK(r.c->planned(10)->recovery == Recovery::None);
    CHECK(r.c->planned(2)->recoveryS == 120 && r.c->planned(0)->recoveryS == 90);
    // Work-only totals are separate from the session.
    double sum = 0;
    for (int i = 0; i < 11; i++) sum += r.c->result(i)->metres;
    CHECK(near(r.c->totals().workMetres, sum, 1e-6) && sum > 1500);
    CHECK(r.c->totals().seconds > r.c->totals().workSeconds + 300);
}

int main() {
    countdownBoundaries();
    leadInNeverScores();
    queuedCatches();
    timeGoingBackwards();
    lengthTypes();
    repeatsAndGroups();
    zeroRestSwitchesAtOnce();
    goalScoring();
    gpsLoss();
    hrGapsAndStaleSensors();
    phaseBoundariesCutReadings();
    outageSpansPhaseBoundaries();
    cancellation();
    armRejectsBadPrograms();
    exampleProgram();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
