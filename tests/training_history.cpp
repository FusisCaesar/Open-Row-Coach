// Host test of the training history: results written beside a recording and read back.
//   g++ -std=c++17 -Wall -Wextra -Werror -Isrc tests/training_history.cpp src/training_history.cpp src/training.cpp -o /tmp/training_history && /tmp/training_history
#include <math.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "../src/training_history.h"
#include "../src/training_presets.h"
#include "stubs/check.h"

using namespace training;
using namespace training_history;

namespace {

struct MemFile : File {
    std::map<int, std::string>& files;
    int session;
    Mode mode;
    size_t pos = 0;
    std::string pending;
    bool failAfter;
    int writes = 0;
    int failAt;
    MemFile(std::map<int, std::string>& f, int s, Mode m, int failWrite) : files(f), session(s), mode(m), failAt(failWrite) {
        failAfter = failWrite >= 0;
        if (m == Mode::Write) files[s] = "";
    }
    bool readLine(char* out, size_t cap) override {
        const std::string& text = files[session];
        if (pos >= text.size()) return false;
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        snprintf(out, cap, "%s", text.substr(pos, end - pos).c_str());
        pos = end + 1;
        return true;
    }
    bool write(const char* text) override {
        if (failAfter && ++writes > failAt) return false;
        files[session] += text;
        return true;
    }
};

struct MemFs : Fs {
    std::map<int, std::string> files;
    int failWrite = -1;
    File* open(int session, Mode mode) override {
        if (mode == Mode::Read && !files.count(session)) return nullptr;
        return new MemFile(files, session, mode, mode == Mode::Write ? failWrite : -1);
    }
    bool remove(int session) override { return files.erase(session) > 0; }
    int sessions(int* out, int cap) override {
        int n = 0;
        for (auto it = files.rbegin(); it != files.rend() && n < cap; ++it) out[n++] = it->first;
        return n;
    }
};

// A finished program driven through the real controller: the example "3 x 500 m".
void runProgram(Controller& c, const Program& p, bool cancelEarly) {
    Sensors s;
    s.gpsValid = true;
    s.hrValid = true;
    s.hr = 150;
    int64_t t = 1000000;
    c.arm(p, t, s);
    double d = 0;
    for (int i = 0; i < 60000 && !c.done(); i++) {
        t += 100000;
        d += 4.1 * 0.1;
        s.distanceM = d;
        if (i % 24 == 0) c.onCatch(t, s);
        else c.tick(t, s);
        if (cancelEarly && i == 600) c.cancel(t);
    }
}

void roundTrip() {
    MemFs mem;
    setFs(&mem);
    Controller c;
    Program p = presets::program(1);
    runProgram(c, p, false);
    CHECK(c.done());
    CHECK(save(c, "3 x 500 m", 42, 1798292460));
    CHECK(mem.files.count(42) == 1);
    CHECK(mem.files[42].find("end\n") != std::string::npos);

    const Record* r = load(42);
    CHECK(r != nullptr);
    if (!r) return;
    CHECK(strcmp(r->head.name, "3 x 500 m") == 0);
    CHECK(r->head.session == 42 && r->head.when == 1798292460);
    CHECK(r->head.outcome == Outcome::Completed);
    CHECK(r->count == c.effortCount() && r->head.efforts == c.effortCount());
    CHECK(r->head.scored == c.scoredEfforts());
    CHECK(r->totals.workStrokes == c.totals().workStrokes);
    for (int i = 0; i < r->count; i++) {
        const EffortResult* a = c.result(i);
        const EffortResult& b = r->efforts[i].result;
        CHECK(a->status == b.status);
        CHECK(a->plan.repeat == b.plan.repeat && a->plan.repeats == b.plan.repeats);
        CHECK(a->strokes == b.strokes);
        CHECK(fabs(a->seconds - b.seconds) < 0.01 && fabs(a->metres - b.metres) < 0.01);
        CHECK(a->primary.metric == b.primary.metric && a->primary.lo == b.primary.lo && a->primary.hi == b.primary.hi);
        CHECK(a->primary.available == b.primary.available && a->primary.percentInRange == b.primary.percentInRange);
        CHECK(strcmp(c.exercise(i)->name, r->efforts[i].name) == 0);
    }
}

void cancelledAndList() {
    MemFs mem;
    setFs(&mem);
    Controller a, b;
    runProgram(a, presets::program(0), true);
    CHECK(a.done() && a.outcome() == Outcome::Cancelled);
    runProgram(b, presets::program(2), false);
    CHECK(save(a, "Mixed, example", 7, 0));  // the comma must not break the file
    CHECK(save(b, "4 x 5 min", 9, 1798300000));

    Summary list_[10];
    int n = list(list_, 10);
    CHECK(n == 2);
    CHECK(list_[0].session == 9 && list_[1].session == 7);  // newest first
    CHECK(strcmp(list_[0].name, "4 x 5 min") == 0);
    CHECK(strcmp(list_[1].name, "Mixed; example") == 0);
    CHECK(list_[1].outcome == Outcome::Cancelled);
    CHECK(list_[1].scored < list_[1].efforts);
    CHECK(list(list_, 1) == 1 && list_[0].session == 9);

    const Record* r = load(7);
    CHECK(r != nullptr);
    if (r) {
        bool sawIncomplete = false, sawNotRun = false;
        for (int i = 0; i < r->count; i++) {
            sawIncomplete = sawIncomplete || r->efforts[i].result.status == Status::Incomplete;
            sawNotRun = sawNotRun || r->efforts[i].result.status == Status::NotRun;
        }
        CHECK(sawIncomplete && sawNotRun);
    }
    CHECK(erase(9));
    CHECK(list(list_, 10) == 1 && list_[0].session == 7);
    CHECK(load(9) == nullptr);
    CHECK(!erase(9));
}

void damaged() {
    MemFs mem;
    setFs(&mem);
    Controller c;
    runProgram(c, presets::program(1), false);
    CHECK(save(c, "3 x 500 m", 5, 0));
    std::string good = mem.files[5];

    mem.files[5] = good.substr(0, good.size() - 4);  // cut off before the end marker
    CHECK(load(5) == nullptr);
    mem.files[5] = "not a training file\n";
    CHECK(load(5) == nullptr);
    Summary s[4];
    CHECK(list(s, 4) == 0);  // a damaged file is left out of the list
    CHECK(load(77) == nullptr);

    // A write that fails part way leaves nothing behind.
    mem.files.clear();
    mem.failWrite = 6;
    CHECK(!save(c, "3 x 500 m", 6, 0));
    CHECK(mem.files.count(6) == 0);
    mem.failWrite = -1;

    CHECK(!save(c, "x", -1, 0));  // no recording to belong to
    Controller idle;
    CHECK(!save(idle, "x", 8, 0));  // not finished
    setFs(nullptr);
    CHECK(!save(c, "x", 8, 0));
    CHECK(load(8) == nullptr);
}

void effortText() {
    Effort e;
    e.result.status = Status::Incomplete;
    e.result.plan.repeat = 2;
    e.result.plan.repeats = 3;
    e.result.plan.groupRepeat = 1;
    e.result.plan.groupRepeats = 4;
    e.result.type = LengthType::Strokes;
    e.result.length = 20;
    e.result.seconds = 49.25;
    e.result.metres = 202.5;
    e.result.strokes = 20;
    e.result.gpsGapS = 3.5;
    e.result.primary = {Metric::Rate, 280, 320, true, 295, 19, 75};
    e.result.secondary = {Metric::HeartRate, 150, 170, false, 0, 0, 0};
    strlcpy(e.name, "20 strokes, hard", sizeof(e.name));
    char line[512];
    effortLine(line, sizeof(line), 3, e);
    CHECK(strstr(line, "20 strokes; hard") != nullptr);
    int index = -1;
    Effort back;
    CHECK(parseEffort(line, index, back));
    CHECK(index == 3);
    CHECK(back.result.status == Status::Incomplete && back.result.plan.groupRepeats == 4);
    CHECK(back.result.primary.average == 295 && back.result.primary.percentInRange == 75);
    CHECK(!back.result.secondary.available && back.result.secondary.metric == Metric::HeartRate);
    CHECK(fabs(back.result.gpsGapS - 3.5) < 0.01);
    CHECK(!parseEffort("e,1,2", index, back));
    CHECK(!parseEffort("x,0,0", index, back));
}

}  // namespace

int main() {
    roundTrip();
    cancelledAndList();
    damaged();
    effortText();
    return TEST_DONE();
}
