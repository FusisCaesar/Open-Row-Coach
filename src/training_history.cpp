#include "training_history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#ifdef ARDUINO
#include <esp_heap_caps.h>
#endif

namespace training_history {

namespace {

using namespace training;

Fs* fs = nullptr;

// One saved training is tens of kilobytes: it lives in PSRAM on the device, allocated on first
// use, and is reused by every load().
Record* recordBuffer() {
    static Record* buffer = nullptr;
    if (!buffer) {
#ifdef ARDUINO
        void* mem = heap_caps_calloc(1, sizeof(Record), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!mem) mem = heap_caps_calloc(1, sizeof(Record), MALLOC_CAP_8BIT);
#else
        void* mem = calloc(1, sizeof(Record));
#endif
        buffer = static_cast<Record*>(mem);
    }
    return buffer;
}

constexpr size_t LINE = 512;

// Commas separate the fields, so a name must not hold one.
void cleanName(char* out, const char* in) {
    size_t n = 0;
    for (; in[n] && n + 1 < NAME_LEN; n++) out[n] = (in[n] == ',' || (unsigned char)in[n] < 32) ? ';' : in[n];
    out[n] = 0;
}

// Splits at commas in place. The last of max fields keeps the rest of the line, commas included.
int split(char* line, char** field, int max) {
    int n = 0;
    char* p = line;
    while (n < max) {
        field[n++] = p;
        if (n == max) break;
        char* comma = strchr(p, ',');
        if (!comma) break;
        *comma = 0;
        p = comma + 1;
    }
    return n;
}

double num(const char* s) { return strtod(s, nullptr); }
long whole(const char* s) { return strtol(s, nullptr, 10); }

char outcomeChar(Outcome o) { return o == Outcome::Completed ? 'c' : o == Outcome::Cancelled ? 'x' : '?'; }
Outcome outcomeOf(const char* s) { return *s == 'c' ? Outcome::Completed : *s == 'x' ? Outcome::Cancelled : Outcome::None; }

void goalFields(char* out, size_t n, const GoalResult& g) {
    snprintf(out, n, "%d,%d,%d,%d,%d,%u,%u", (int)g.metric, (int)g.lo, (int)g.hi, g.available ? 1 : 0, (int)g.average,
             (unsigned)g.samples, (unsigned)g.percentInRange);
}

void readGoal(char** f, GoalResult& g) {
    g.metric = (Metric)whole(f[0]);
    g.lo = (int16_t)whole(f[1]);
    g.hi = (int16_t)whole(f[2]);
    g.available = whole(f[3]) != 0;
    g.average = (int16_t)whole(f[4]);
    g.samples = (uint32_t)whole(f[5]);
    g.percentInRange = (uint8_t)whole(f[6]);
}

constexpr int EFFORT_FIELDS = 1 + 1 + 19 + 14 + 1;  // e, index, 19 figures, two goals, name

}  // namespace

void effortLine(char* out, size_t cap, int index, const Effort& e) {
    const EffortResult& r = e.result;
    char p[96], s[96], name[NAME_LEN];
    goalFields(p, sizeof(p), r.primary);
    goalFields(s, sizeof(s), r.secondary);
    cleanName(name, e.name);
    snprintf(out, cap, "e,%d,%d,%d,%d,%d,%d,%d,%d,%u,%.2f,%.2f,%u,%u,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.2f,%s,%s,%s\n", index,
             (int)r.status, (int)r.plan.step, (int)r.plan.repeat, (int)r.plan.repeats, (int)r.plan.groupRepeat,
             (int)r.plan.groupRepeats, (int)r.type, (unsigned)r.length, r.seconds, r.metres, (unsigned)r.strokes,
             (unsigned)r.validStrokes, r.gpsGapS, r.hrGapS, r.hrSeconds, r.avgSplitS, r.avgRate, r.avgMetresPerStroke,
             r.avgHr, p, s, name);
}

bool parseEffort(const char* text, int& index, Effort& e) {
    char line[LINE];
    strlcpy(line, text, sizeof(line));
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
    char* f[EFFORT_FIELDS];
    if (split(line, f, EFFORT_FIELDS) != EFFORT_FIELDS || strcmp(f[0], "e") != 0) return false;
    e = Effort{};
    EffortResult& r = e.result;
    index = (int)whole(f[1]);
    r.status = (Status)whole(f[2]);
    r.plan.step = (uint8_t)whole(f[3]);
    r.plan.repeat = (uint8_t)whole(f[4]);
    r.plan.repeats = (uint8_t)whole(f[5]);
    r.plan.groupRepeat = (uint8_t)whole(f[6]);
    r.plan.groupRepeats = (uint8_t)whole(f[7]);
    r.type = (LengthType)whole(f[8]);
    r.length = (uint32_t)whole(f[9]);
    r.seconds = num(f[10]);
    r.metres = num(f[11]);
    r.strokes = (uint16_t)whole(f[12]);
    r.validStrokes = (uint16_t)whole(f[13]);
    r.gpsGapS = num(f[14]);
    r.hrGapS = num(f[15]);
    r.hrSeconds = num(f[16]);
    r.avgSplitS = (float)num(f[17]);
    r.avgRate = (float)num(f[18]);
    r.avgMetresPerStroke = (float)num(f[19]);
    r.avgHr = (float)num(f[20]);
    readGoal(f + 21, r.primary);
    readGoal(f + 28, r.secondary);
    strlcpy(e.name, f[35], sizeof(e.name));
    return index >= 0 && index < MAX_EFFORTS;
}

void setFs(Fs* f) { fs = f; }

bool save(const Controller& ctl, const char* programName, int session, int64_t when) {
    if (!fs || session < 0 || !ctl.done()) return false;

    Summary head;
    cleanName(head.name, programName ? programName : "");
    head.session = session;
    head.when = when;
    head.outcome = ctl.outcome();
    const Totals& t = ctl.totals();

    File* f = fs->open(session, Mode::Write);
    if (!f) return false;
    char line[LINE];
    bool ok = f->write("training,1\n");
    snprintf(line, sizeof(line), "name,%s\nwhen,%lld\noutcome,%c\n", head.name, (long long)when, outcomeChar(head.outcome));
    ok = ok && f->write(line);
    snprintf(line, sizeof(line), "totals,%.2f,%.2f,%u,%.2f,%.2f,%u\nefforts,%d,%d\n", t.seconds, t.metres,
             (unsigned)t.strokes, t.workSeconds, t.workMetres, (unsigned)t.workStrokes, ctl.effortCount(),
             ctl.scoredEfforts());
    ok = ok && f->write(line);
    for (int i = 0; ok && i < ctl.effortCount(); i++) {
        const EffortResult* r = ctl.result(i);
        const Exercise* ex = ctl.exercise(i);
        if (!r) continue;
        Effort e;
        e.result = *r;
        if (const PlannedEffort* pe = ctl.planned(i)) e.result.plan = *pe;
        if (ex) strlcpy(e.name, ex->name, sizeof(e.name));
        effortLine(line, sizeof(line), i, e);
        ok = f->write(line);
    }
    ok = ok && f->write("end\n");
    delete f;
    if (!ok) fs->remove(session);
    return ok;
}

namespace {

// Reads a results file into head, and its efforts into `into` unless that is null (a list only
// needs the head).
bool read(int session, Summary& h, Totals& totals, Record* into) {
    File* f = fs ? fs->open(session, Mode::Read) : nullptr;
    if (!f) return false;
    h = Summary{};
    totals = Totals{};
    char line[LINE];
    bool header = false, end = false;
    int count = 0;
    h.session = session;
    while (f->readLine(line, sizeof(line))) {
        char* fld[8];
        if (!header) {
            if (strcmp(line, "training,1") != 0) break;
            header = true;
            continue;
        }
        if (line[0] == 'e' && line[1] == ',') {
            if (!into) {
                end = true;
                break;
            }
            int index;
            Effort e;
            if (parseEffort(line, index, e)) {
                into->efforts[index] = e;
                if (index + 1 > count) count = index + 1;
            }
            continue;
        }
        if (strcmp(line, "end") == 0) {
            end = true;
            break;
        }
        int n = split(line, fld, 8);
        if (n >= 2 && strcmp(fld[0], "name") == 0) strlcpy(h.name, fld[1], sizeof(h.name));
        else if (n >= 2 && strcmp(fld[0], "when") == 0) h.when = strtoll(fld[1], nullptr, 10);
        else if (n >= 2 && strcmp(fld[0], "outcome") == 0) h.outcome = outcomeOf(fld[1]);
        else if (n >= 7 && strcmp(fld[0], "totals") == 0) {
            totals.seconds = num(fld[1]);
            totals.metres = num(fld[2]);
            totals.strokes = (uint32_t)whole(fld[3]);
            totals.workSeconds = num(fld[4]);
            totals.workMetres = num(fld[5]);
            totals.workStrokes = (uint32_t)whole(fld[6]);
        } else if (n >= 3 && strcmp(fld[0], "efforts") == 0) {
            h.efforts = (uint16_t)whole(fld[1]);
            h.scored = (uint16_t)whole(fld[2]);
        }
    }
    delete f;
    if (!header || !end || (into && count != h.efforts)) return false;
    h.seconds = (float)totals.seconds;
    h.workMetres = (float)totals.workMetres;
    h.workStrokes = totals.workStrokes;
    if (into) into->count = count;
    return true;
}

}  // namespace

int list(Summary* out, int cap) {
    if (!fs || cap <= 0) return 0;
    std::vector<int> numbers(cap);
    int found = fs->sessions(numbers.data(), cap);
    int n = 0;
    Totals totals;
    for (int i = 0; i < found && n < cap; i++)
        if (read(numbers[i], out[n], totals, nullptr)) n++;
    return n;
}

const Record* load(int session) {
    Record* record = recordBuffer();
    if (!record || !read(session, record->head, record->totals, record)) return nullptr;
    return record;
}

bool erase(int session) { return fs && fs->remove(session); }

}  // namespace training_history
