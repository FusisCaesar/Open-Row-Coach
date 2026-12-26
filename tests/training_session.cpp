// Host test of the Training session: recording ownership, phase laps, queued catches, refused
// starts, early stops and the automatic stop. A fake recorder mimics metrics::start/stop/lap
// (including the hooks the firmware calls), so everything runs on a scripted clock:
//   g++ -std=c++17 -Wall -Wextra -Werror -Isrc tests/training_session.cpp src/training.cpp src/training_session.cpp -o /tmp/training_session
//   /tmp/training_session
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "../src/training_session.h"

using namespace training;

static int failures = 0;
static int checks = 0;
static const char* currentTest = "";

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        checks++;                                                                         \
        if (!(cond)) {                                                                    \
            failures++;                                                                   \
            printf("FAIL %s:%d  %s  (in %s)\n", __FILE__, __LINE__, #cond, currentTest);  \
        }                                                                                 \
    } while (0)

constexpr int64_t SEC = 1000000;

// Stands in for metrics.cpp: the same guards and the same hooks at the same places.
struct Recorder : Platform {
    Session* session = nullptr;
    int64_t now = 0;
    double distance = 0;
    bool gps = true;
    bool refuseStart = false;
    bool running = false;
    bool inCatch = false;
    int lapNo = 1;
    int starts = 0, stops = 0, closedLaps = 0, finalLaps = 0;
    bool stopInsideCatch = false;
    std::vector<std::pair<std::string, std::string>> notes;

    int64_t nowUs() override { return now; }
    Sensors sensors() override {
        Sensors s;
        s.gpsValid = gps;
        s.distanceM = distance;
        s.hrValid = true;
        s.hr = 150;
        return s;
    }
    bool recording() override { return running; }
    bool startRecording() override { return manualStart(); }
    void stopRecording() override { manualStop(); }
    void lap() override { manualLap(); }
    int lapNumber() override { return lapNo; }
    void note(const char* k, const char* v) override { notes.push_back({k, v}); }

    bool manualStart() {
        if (running || refuseStart || session->blocksStart()) return running;
        running = true;
        lapNo = 1;
        starts++;
        return true;
    }
    void manualLap() {
        if (!running || session->blocksLap()) return;
        closedLaps++;
        lapNo++;
    }
    void manualStop() {
        if (!running) return;
        if (inCatch) stopInsideCatch = true;
        session->beforeStop(now);
        closedLaps++;
        finalLaps++;
        running = false;
        stops++;
    }

    std::string note(const std::string& key) const {
        for (const auto& n : notes)
            if (n.first == key) return n.second;
        return "";
    }
};

struct Rig {
    Recorder rec;
    std::unique_ptr<Session> s;
    int64_t nextCatch = 0;
    int64_t period = 2 * SEC;  // 30 spm
    double speed = 4.0;        // m/s

    Rig() {
        s.reset(new Session(rec));
        rec.session = s.get();
        rec.now = 100 * SEC;
        nextCatch = rec.now + period;
    }

    void catchNow() {
        rec.inCatch = true;
        s->onCatch(nextCatch);
        rec.inCatch = false;
        nextCatch += period;
    }
    // One 10 ms loop pass: stroke callback (queue), then the main loop update.
    void step() {
        rec.now += 10000;
        rec.distance += speed * 0.01;
        if (rec.now >= nextCatch) catchNow();
        s->update();
    }
    void run(double seconds) {
        int n = (int)(seconds * 100);
        for (int i = 0; i < n; i++) step();
    }
    void runUntilDone(double maxSeconds) {
        for (int i = 0; i < (int)(maxSeconds * 100) && rec.running; i++) step();
    }
};

static Exercise ex(LengthType type, uint32_t length, const char* name = "Test") {
    Exercise e;
    setName(e.name, name);
    e.type = type;
    e.length = length;
    e.primary = {Metric::Split500, 600, 3600};
    return e;
}

static Program prog(std::initializer_list<Exercise> list, int leadIn = 3) {
    Program p;
    setName(p.name, "Prog");
    p.leadIn = (uint8_t)leadIn;
    for (const Exercise& e : list) {
        p.steps[p.stepCount].exercise = e;
        p.stepCount++;
    }
    return p;
}

static void testRefusals() {
    currentTest = "refusals";
    {
        Rig r;
        r.rec.refuseStart = true;
        ArmResult a = r.s->arm(prog({ex(LengthType::Strokes, 5)}));
        CHECK(!a.ok() && a.refusal == Refusal::Blocked);
        CHECK(!r.s->active() && !r.s->ownsSession() && !r.s->finished());
        CHECK(r.s->controller().phase() == Phase::Idle);
        CHECK(!r.rec.running && r.rec.starts == 0 && r.rec.notes.empty());
        r.run(10);
        CHECK(r.rec.closedLaps == 0 && r.rec.stops == 0);
        // The same session can arm once the recorder lets it.
        r.rec.refuseStart = false;
        CHECK(r.s->arm(prog({ex(LengthType::Strokes, 5)})).ok());
        CHECK(r.s->active());
    }
    {
        Rig r;
        Program empty = prog({});
        ArmResult a = r.s->arm(empty);
        CHECK(a.refusal == Refusal::Invalid && a.err == Err::NoSteps);
        CHECK(!r.rec.running && r.rec.starts == 0);
    }
    {
        Rig r;
        r.rec.manualStart();  // a manual recording is already running
        ArmResult a = r.s->arm(prog({ex(LengthType::Strokes, 5)}));
        CHECK(a.refusal == Refusal::Busy);
        CHECK(!r.s->active() && r.rec.running && r.rec.starts == 1);
        r.rec.manualStop();
        CHECK(r.s->arm(prog({ex(LengthType::Strokes, 5)})).ok());
        CHECK(r.s->arm(prog({ex(LengthType::Strokes, 5)})).refusal == Refusal::Busy);
    }
}

static void testFullProgram() {
    currentTest = "full program";
    Rig r;
    // Lead-in 3, then A x2 (6 strokes, 4 s between), 2 s recovery, B 10 s.
    Program p = prog({ex(LengthType::Strokes, 6, "A"), ex(LengthType::Seconds, 10, "B")});
    p.steps[0].repeats = 2;
    p.steps[0].betweenRepeatsS = 4;
    p.steps[0].afterS = 2;
    CHECK(r.s->arm(p).ok());
    CHECK(r.s->ownsSession() && r.rec.running && r.rec.starts == 1);
    CHECK(r.rec.note("kind") == "training" && r.rec.note("training_program") == "Prog");
    CHECK(r.rec.note("training_efforts") == "3");
    CHECK(r.rec.note("training_lap_1") == "leadin;strokes=3");

    r.runUntilDone(120);
    CHECK(!r.rec.running && r.rec.stops == 1);
    CHECK(!r.rec.stopInsideCatch);
    CHECK(r.s->finished() && !r.s->active() && !r.s->ownsSession());
    CHECK(r.s->controller().outcome() == Outcome::Completed);
    CHECK(r.s->controller().scoredEfforts() == 3);
    // Lead-in, A1, recovery, A2, recovery, B: six laps, the last one closed by the stop.
    CHECK(r.rec.closedLaps == 6);
    CHECK(r.rec.finalLaps == 1);
    CHECK(r.rec.note("training_lap_2").rfind("work;effort=1/3;repeat=1/2;", 0) == 0);
    CHECK(r.rec.note("training_lap_2").find("length=6strokes;exercise=A") != std::string::npos);
    CHECK(r.rec.note("training_goal_2") == "primary=split500:600-3600");
    CHECK(r.rec.note("training_lap_3") == "recovery;after=1/3;seconds=4");
    CHECK(r.rec.note("training_lap_5") == "recovery;after=2/3;seconds=2");
    CHECK(r.rec.note("training_lap_6").rfind("work;effort=3/3;", 0) == 0);
    CHECK(r.rec.note("training_lap_7").empty());
    CHECK(r.rec.note("training_outcome") == "completed");
    CHECK(r.rec.note("training_efforts_complete") == "3/3");

    // Results stay readable until dismissed; a new arm replaces them.
    CHECK(r.s->controller().result(0)->status == Status::Complete);
    r.s->dismiss();
    CHECK(!r.s->finished());
    // Nothing more happens after the stop.
    int laps = r.rec.closedLaps;
    r.run(20);
    CHECK(r.rec.closedLaps == laps && r.rec.stops == 1);
}

static void testZeroRecoveryLaps() {
    currentTest = "zero recovery";
    Rig r;
    Program p = prog({ex(LengthType::Strokes, 4)}, 3);
    p.steps[0].repeats = 3;
    CHECK(r.s->arm(p).ok());
    r.runUntilDone(120);
    CHECK(r.s->controller().scoredEfforts() == 3);
    // Lead-in plus three back-to-back efforts, no recovery laps.
    CHECK(r.rec.closedLaps == 4 && r.rec.finalLaps == 1 && r.rec.stops == 1);
    CHECK(r.rec.note("training_lap_4").rfind("work;effort=3/3;repeat=3/3;", 0) == 0);
}

static void testQueuedCatches() {
    currentTest = "queued catches";
    Rig r;
    // A stalled loop: lead-in, the first effort and its end all arrive in one batch.
    Program p = prog({ex(LengthType::Strokes, 1)}, 3);
    CHECK(r.s->arm(p).ok());
    int64_t t0 = r.rec.now;
    for (int i = 1; i <= 5; i++) {
        r.rec.inCatch = true;
        r.s->onCatch(t0 + i * 2 * SEC);
        r.rec.inCatch = false;
    }
    CHECK(r.s->queued() == 5);
    CHECK(r.rec.running && r.rec.stops == 0);  // nothing is stopped from the callback
    r.rec.now = t0 + 11 * SEC;
    r.rec.distance += 40;
    r.s->update();
    CHECK(r.s->queued() == 0);
    CHECK(!r.rec.running && r.rec.stops == 1 && !r.rec.stopInsideCatch);
    CHECK(r.s->controller().outcome() == Outcome::Completed);
    CHECK(r.s->controller().result(0)->strokes == 1);
    // The phase change inside the batch still got its lap: lead-in, then the effort as the final lap.
    CHECK(r.rec.closedLaps == 2 && r.rec.finalLaps == 1);

    // More queued catches than the queue holds are not lost or reordered.
    Rig q;
    Program big = prog({ex(LengthType::Strokes, 30)}, 3);
    CHECK(q.s->arm(big).ok());
    int64_t b0 = q.rec.now;
    for (int i = 1; i <= 25; i++) q.s->onCatch(b0 + i * 2 * SEC);
    CHECK(q.s->queued() == 16);
    q.rec.now = b0 + 51 * SEC;
    q.s->update();
    CHECK(q.s->controller().totals().strokes == 25);
    CHECK(q.rec.running);

    // A catch from before the Arm tap is not a lead-in stroke.
    Rig o;
    o.rec.now = 500 * SEC;
    CHECK(o.s->arm(prog({ex(LengthType::Strokes, 3)})).ok());
    o.s->onCatch(499 * SEC);
    CHECK(o.s->queued() == 0);
}

static void testCancel() {
    currentTest = "cancel";
    Rig r;
    Program p = prog({ex(LengthType::Strokes, 6), ex(LengthType::Strokes, 6)}, 3);
    p.steps[0].afterS = 5;
    CHECK(r.s->arm(p).ok());
    r.run(3 * 2 + 4 * 2 + 1);  // lead-in plus part way into the first effort
    CHECK(r.s->controller().phase() == Phase::Work);
    int lapsBefore = r.rec.closedLaps;
    r.s->cancel();
    CHECK(!r.rec.running && r.rec.stops == 1 && r.rec.finalLaps == 1);
    CHECK(r.rec.closedLaps == lapsBefore + 1);
    CHECK(r.s->finished() && !r.s->active());
    CHECK(r.s->controller().outcome() == Outcome::Cancelled);
    CHECK(r.s->controller().result(0)->status == Status::Incomplete);
    CHECK(r.s->controller().result(1)->status == Status::NotRun);
    CHECK(r.rec.note("training_outcome") == "cancelled");
    r.s->cancel();  // a second cancel does nothing
    CHECK(r.rec.stops == 1 && r.rec.finalLaps == 1);

    // Stopped from elsewhere (Shelly button, shutdown): the same result, still one final lap.
    Rig e;
    CHECK(e.s->arm(p).ok());
    e.run(30);
    e.rec.manualStop();
    CHECK(e.rec.stops == 1 && e.rec.finalLaps == 1);
    CHECK(e.s->controller().outcome() == Outcome::Cancelled);
    CHECK(!e.s->active());
    e.run(5);
    CHECK(e.rec.stops == 1 && e.rec.finalLaps == 1);

    // Cancelled in the lead-in: nothing was scored.
    Rig l;
    CHECK(l.s->arm(p).ok());
    l.run(2);
    l.s->cancel();
    CHECK(l.s->controller().outcome() == Outcome::Cancelled);
    CHECK(l.s->controller().scoredEfforts() == 0);
    CHECK(l.s->controller().result(0)->status == Status::NotRun);

    // The recorder vanishing without a stop is also closed out.
    Rig g;
    CHECK(g.s->arm(p).ok());
    g.run(10);
    g.rec.running = false;
    g.s->update();
    CHECK(!g.s->active() && g.s->controller().outcome() == Outcome::Cancelled);
}

static void testOwnership() {
    currentTest = "ownership";
    Rig r;
    Program p = prog({ex(LengthType::Strokes, 6)}, 3);
    CHECK(r.s->arm(p).ok());
    r.run(3);
    int laps = r.rec.closedLaps;
    r.rec.manualLap();  // a manual lap during training
    CHECK(r.rec.closedLaps == laps);
    r.rec.manualStart();  // a competing start
    CHECK(r.rec.starts == 1);
    CHECK(r.s->blocksStart() && r.s->blocksLap());
    CHECK(r.s->arm(p).refusal == Refusal::Busy);

    r.runUntilDone(120);
    CHECK(!r.rec.running);
    CHECK(!r.s->blocksStart() && !r.s->blocksLap());
    // Back to normal: a manual recording and laps work again.
    CHECK(r.rec.manualStart() && r.rec.running);
    int before = r.rec.closedLaps;
    r.rec.manualLap();
    CHECK(r.rec.closedLaps == before + 1);
    r.rec.manualStop();
    // Results of the finished training survive, and a new arm replaces them.
    CHECK(r.s->finished());
    CHECK(r.s->arm(p).ok());
    CHECK(!r.s->finished() && r.s->active());
}

static void testSensorsAndTotals() {
    currentTest = "sensors";
    Rig r;
    Program p = prog({ex(LengthType::Metres, 100)}, 3);
    CHECK(r.s->arm(p).ok());
    r.runUntilDone(120);
    CHECK(r.s->controller().outcome() == Outcome::Completed);
    const EffortResult* e = r.s->controller().result(0);
    CHECK(e->metres > 99 && e->metres < 101);
    // Session totals cover the lead-in too; work totals do not.
    const Totals& t = r.s->controller().totals();
    CHECK(t.seconds > e->seconds + 5);
    CHECK(t.workSeconds < t.seconds);
    CHECK(t.metres > t.workMetres);
    CHECK(r.rec.finalLaps == 1 && r.rec.closedLaps == 2);
}

static void testStalledLoopAndGpsLoss() {
    currentTest = "stalled loop";
    Rig r;
    Program p = prog({ex(LengthType::Seconds, 10, "A"), ex(LengthType::Seconds, 10, "B")}, 3);
    p.steps[0].afterS = 5;
    CHECK(r.s->arm(p).ok());
    r.run(10);  // lead-in 2, 4, 6 s; the fourth catch at 8 s starts effort one
    CHECK(r.s->controller().phase() == Phase::Work && r.s->controller().currentEffort() == 0);
    // The loop stops for 20 s with the GPS gone: the end of effort one and of the recovery pass unseen.
    r.rec.gps = false;
    r.rec.now += 20 * SEC;
    r.rec.distance += 80;
    r.nextCatch = r.rec.now + r.period;
    r.s->update();
    CHECK(r.rec.running && r.s->controller().phase() == Phase::Work && r.s->controller().currentEffort() == 1);
    // One lap change per update(): a stall over two boundaries gives one lap, not one per phase. The scores stay exact.
    CHECK(r.rec.closedLaps == 2);
    CHECK(r.s->controller().result(0)->status == Status::Complete);
    CHECK(r.s->view().gpsLost == true);
    r.rec.gps = true;
    r.runUntilDone(60);
    CHECK(!r.rec.running && r.rec.stops == 1 && r.rec.finalLaps == 1 && r.rec.closedLaps == 3);
    const EffortResult* a = r.s->controller().result(0);
    const EffortResult* b = r.s->controller().result(1);
    CHECK(a->gpsGapS > 7.5 && a->gpsGapS < 8.5 && a->metres < 12);
    CHECK(b->gpsGapS > 6.5 && b->gpsGapS < 7.5 && b->metres < 20);  // the 80 m of the outage is not credited
    CHECK(r.s->controller().outcome() == Outcome::Completed && r.s->controller().scoredEfforts() == 2);
}

static void testExampleProgram() {
    currentTest = "example program";
    Rig r;
    // 5 lead-in -> 3 x 500 m with 90 s between -> 2 min -> 4 x (20 strokes hard + 10 strokes easy)
    Program p = prog({ex(LengthType::Metres, 500, "500"), ex(LengthType::Strokes, 20, "Hard"), ex(LengthType::Strokes, 10, "Easy")}, 5);
    p.steps[0].repeats = 3;
    p.steps[0].betweenRepeatsS = 90;
    p.steps[0].afterS = 120;
    CHECK(groupSteps(p, 1, 2, 4));
    CHECK(r.s->arm(p).ok());
    CHECK(r.s->controller().effortCount() == 11);
    r.runUntilDone(1500);
    CHECK(!r.rec.running && r.rec.stops == 1 && r.s->finished());
    CHECK(r.s->controller().outcome() == Outcome::Completed);
    CHECK(r.s->controller().scoredEfforts() == 11);
    // Lead-in, 11 efforts, and the recoveries after efforts 1, 2 and 3: one lap each, the last closed by the stop.
    CHECK(r.rec.closedLaps == 1 + 11 + 3);
    CHECK(r.rec.finalLaps == 1 && !r.rec.stopInsideCatch);
    CHECK(r.rec.note("training_efforts") == "11" && r.rec.note("training_efforts_complete") == "11/11");
    CHECK(r.rec.note("training_lap_15").rfind("work;effort=11/11;repeat=1/1;group=4/4;", 0) == 0);
    CHECK(r.rec.note("training_lap_16").empty());
}

int main() {
    testRefusals();
    testFullProgram();
    testZeroRecoveryLaps();
    testQueuedCatches();
    testCancel();
    testOwnership();
    testSensorsAndTotals();
    testStalledLoopAndGpsLoss();
    testExampleProgram();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
