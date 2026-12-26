#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Data model for Training mode: exercises, programs and the flat list of efforts a program
// expands to. Plain data and pure functions only (no Arduino, storage or clock), so the same
// header serves the saved library, the editor, the runtime controller and the host tests.
//
// An exercise is one measured effort: one positive length (metres, strokes or seconds shown as
// mm:ss), a primary target range and an optional secondary range on a different metric.
//
// A program is a list of steps. Every step holds its own COPY of an exercise, so editing the
// library afterwards can never change a saved program. A step repeats on its own, with timed
// recovery between its repeats (betweenRepeatsS) that is separate from the recovery before the
// next step (afterS). Neighbouring steps can be joined in one group, which repeats as a whole
// (one level only, groups never nest). A recovery after the final effort is never kept or
// played: validate() rejects one, normalize() clears it and plan() never emits it.
//
// Example, "5 lead-in strokes -> 3 x 500 m with 90 s between efforts -> 2 min recovery ->
// 4 x (20 strokes hard + 10 strokes easy)":
//   leadIn 5; step 0: 500 m, repeats 3, betweenRepeatsS 90, afterS 120;
//   steps 1 and 2 in group 1 (repeats 4): 20 strokes hard, 10 strokes easy.  11 efforts.
namespace training {

constexpr int NAME_LEN = 24;       // bytes including the terminating NUL
constexpr int MAX_LIBRARY = 16;    // saved exercises
constexpr int MAX_PROGRAMS = 8;    // saved programs
constexpr int MAX_STEPS = 12;      // steps in one program
constexpr int MAX_GROUPS = 4;      // repeated groups in one program
constexpr int MAX_REPEATS = 50;    // per step and per group
constexpr int MAX_EFFORTS = 200;   // scored efforts a program may expand to
constexpr uint16_t MAX_REST_S = 3600;

constexpr uint32_t MAX_METRES = 50000;
constexpr uint32_t MAX_STROKES = 5000;
constexpr uint32_t MAX_SECONDS = 10800;  // 3:00:00, shown as mm:ss

constexpr uint8_t LEAD_IN_CHOICES[] = {3, 5, 10};
constexpr uint8_t DEFAULT_LEAD_IN = 5;

enum class LengthType : uint8_t { None = 0, Metres = 1, Strokes = 2, Seconds = 3 };

// Fixed-point units of a goal range:
//   Split500        tenths of a second per 500 m (2:00.0 = 1200). lo is the fast end, hi the slow end.
//   Rate            tenths of a stroke per minute (25.0 spm = 250)
//   MetresPerStroke tenths of a metre (9.5 m = 95)
//   HeartRate       beats per minute
enum class Metric : uint8_t { None = 0, Split500 = 1, Rate = 2, MetresPerStroke = 3, HeartRate = 4 };

constexpr int metricScale(Metric m) { return m == Metric::HeartRate ? 1 : 10; }

constexpr int16_t metricMin(Metric m) {
    switch (m) {
        case Metric::Split500: return 600;   // 1:00.0 /500 m
        case Metric::Rate: return 100;       // 10.0 spm
        case Metric::MetresPerStroke: return 20;  // 2.0 m
        case Metric::HeartRate: return 30;
        default: return 0;
    }
}

constexpr int16_t metricMax(Metric m) {
    switch (m) {
        case Metric::Split500: return 3600;  // 6:00.0 /500 m
        case Metric::Rate: return 600;       // 60.0 spm
        case Metric::MetresPerStroke: return 200;  // 20.0 m
        case Metric::HeartRate: return 250;
        default: return 0;
    }
}

struct Goal {
    Metric metric = Metric::None;
    int16_t lo = 0;
    int16_t hi = 0;
};

struct Exercise {
    char name[NAME_LEN] = {};
    LengthType type = LengthType::None;
    uint32_t length = 0;  // metres, strokes or seconds, by type
    Goal primary;
    Goal secondary;       // metric None when unused
};

struct Step {
    Exercise exercise;          // a copy, owned by the program
    uint8_t repeats = 1;        // 1..MAX_REPEATS
    uint16_t betweenRepeatsS = 0;  // recovery between this step's repeats; 0 when repeats == 1
    uint16_t afterS = 0;        // recovery before the next step; 0 on the last step of a group
                                // (the group's afterS applies) and on the final step
    uint8_t group = 0;          // 0 = not grouped, else 1-based index into Program::groups
};

struct Group {
    uint8_t repeats = 1;           // 1..MAX_REPEATS
    uint16_t betweenRepeatsS = 0;  // recovery between group repeats; 0 when repeats == 1
    uint16_t afterS = 0;           // recovery before the next step; 0 when the group ends the program
};

struct Program {
    char name[NAME_LEN] = {};
    uint8_t leadIn = DEFAULT_LEAD_IN;  // 3, 5 or 10 lead-in strokes
    uint8_t stepCount = 0;
    uint8_t groupCount = 0;
    Step steps[MAX_STEPS];
    Group groups[MAX_GROUPS];  // in order of their first step; group g covers steps with group == g + 1
};

enum class Err : uint8_t {
    Ok = 0,
    BadName,         // empty, too long, control characters or invalid UTF-8
    BadLength,       // not positive, or beyond the maximum for its type
    BadPrimary,      // missing, outside the metric's limits or lo > hi
    BadSecondary,    // outside limits, lo > hi, or the same metric as the primary
    NoSteps,
    TooManySteps,
    BadRepeats,
    BadRest,         // recovery above MAX_REST_S
    BadLeadIn,       // not 3, 5 or 10
    BadGroup,        // groups not numbered in order, split, empty or too many
    IgnoredRest,     // a recovery that can never play (after the final effort, last step of a
                     // group, or between repeats of something that repeats once)
    TooManyEfforts,  // expands past MAX_EFFORTS
};

constexpr bool validLeadIn(int strokes) { return strokes == 3 || strokes == 5 || strokes == 10; }

constexpr bool validLength(LengthType type, uint32_t length) {
    switch (type) {
        case LengthType::Metres: return length >= 1 && length <= MAX_METRES;
        case LengthType::Strokes: return length >= 1 && length <= MAX_STROKES;
        case LengthType::Seconds: return length >= 1 && length <= MAX_SECONDS;
        default: return false;
    }
}

constexpr bool validRange(const Goal& g) {
    return g.metric != Metric::None && g.lo >= metricMin(g.metric) && g.hi <= metricMax(g.metric) && g.lo <= g.hi;
}

// A name is 1..NAME_LEN-1 bytes of well-formed UTF-8 without control characters, and not blank.
inline bool validName(const char* s) {
    if (!s) return false;
    size_t len = strnlen(s, NAME_LEN);
    if (len == 0 || len >= (size_t)NAME_LEN) return false;
    bool visible = false;
    for (size_t i = 0; i < len;) {
        uint8_t c = (uint8_t)s[i];
        size_t extra = 0;
        if (c < 0x20 || c == 0x7F) return false;
        if (c >= 0xF8) return false;
        if (c >= 0xF0) extra = 3;
        else if (c >= 0xE0) extra = 2;
        else if (c >= 0xC0) extra = 1;
        else if (c >= 0x80) return false;
        for (size_t k = 1; k <= extra; k++)
            if (i + k >= len || ((uint8_t)s[i + k] & 0xC0) != 0x80) return false;
        if (c != ' ') visible = true;
        i += 1 + extra;
    }
    return visible;
}

// Copies src into dst (NAME_LEN bytes): trims blanks and control characters, never cuts a
// character in half. The result passes validName() unless nothing usable is left.
inline void setName(char* dst, const char* src) {
    dst[0] = 0;
    if (!src) return;
    size_t start = 0, end = strlen(src);
    while (start < end && ((uint8_t)src[start] <= ' ' || src[start] == 0x7F)) start++;
    while (end > start && ((uint8_t)src[end - 1] <= ' ' || src[end - 1] == 0x7F)) end--;
    size_t n = 0;
    for (size_t i = start; i < end;) {
        uint8_t c = (uint8_t)src[i];
        size_t clen = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        if (i + clen > end) break;
        bool ok = c >= 0x20 && c != 0x7F;
        for (size_t k = 1; ok && k < clen; k++) ok = ((uint8_t)src[i + k] & 0xC0) == 0x80;
        if (ok && n + clen < (size_t)NAME_LEN) {
            memcpy(dst + n, src + i, clen);
            n += clen;
        } else if (ok) {
            break;
        }
        i += clen;
    }
    dst[n] = 0;
}

inline Err validateExercise(const Exercise& e) {
    if (!validName(e.name)) return Err::BadName;
    if (!validLength(e.type, e.length)) return Err::BadLength;
    if (!validRange(e.primary)) return Err::BadPrimary;
    if (e.secondary.metric == Metric::None) {
        if (e.secondary.lo != 0 || e.secondary.hi != 0) return Err::BadSecondary;
    } else if (!validRange(e.secondary) || e.secondary.metric == e.primary.metric) {
        return Err::BadSecondary;
    }
    return Err::Ok;
}

// First step and one past the last step of the group a step belongs to; for an ungrouped step
// just the step itself.
inline void stepSpan(const Program& p, int step, int& first, int& end) {
    first = step;
    end = step + 1;
    int g = p.steps[step].group;
    if (!g) return;
    while (first > 0 && p.steps[first - 1].group == g) first--;
    while (end < p.stepCount && p.steps[end].group == g) end++;
}

// Efforts the program expands to, saturating at MAX_EFFORTS + 1. Assumes valid structure.
inline int countEfforts(const Program& p) {
    long total = 0;
    for (int s = 0; s < p.stepCount; s++) {
        int g = p.steps[s].group;
        long mult = (g >= 1 && g <= p.groupCount) ? p.groups[g - 1].repeats : 1;
        total += mult * p.steps[s].repeats;
        if (total > MAX_EFFORTS) return MAX_EFFORTS + 1;
    }
    return (int)total;
}

// Structure and settings of a whole program. Ok means it can be saved and armed.
inline Err validateProgram(const Program& p) {
    if (!validName(p.name)) return Err::BadName;
    if (!validLeadIn(p.leadIn)) return Err::BadLeadIn;
    if (p.stepCount == 0) return Err::NoSteps;
    if (p.stepCount > MAX_STEPS) return Err::TooManySteps;
    if (p.groupCount > MAX_GROUPS) return Err::BadGroup;

    int expected = 1;
    int cur = 0;
    for (int i = 0; i < p.stepCount; i++) {
        const Step& s = p.steps[i];
        Err e = validateExercise(s.exercise);
        if (e != Err::Ok) return e;
        if (s.repeats < 1 || s.repeats > MAX_REPEATS) return Err::BadRepeats;
        if (s.betweenRepeatsS > MAX_REST_S || s.afterS > MAX_REST_S) return Err::BadRest;
        if (s.group > p.groupCount) return Err::BadGroup;
        if (s.group == 0) {
            cur = 0;
        } else if (s.group != cur) {
            if (s.group != expected) return Err::BadGroup;
            cur = s.group;
            expected++;
        }
    }
    if (expected - 1 != p.groupCount) return Err::BadGroup;
    for (int g = 0; g < p.groupCount; g++) {
        const Group& grp = p.groups[g];
        if (grp.repeats < 1 || grp.repeats > MAX_REPEATS) return Err::BadRepeats;
        if (grp.betweenRepeatsS > MAX_REST_S || grp.afterS > MAX_REST_S) return Err::BadRest;
    }

    for (int i = 0; i < p.stepCount; i++) {
        const Step& s = p.steps[i];
        if (s.repeats == 1 && s.betweenRepeatsS) return Err::IgnoredRest;
        bool lastInGroup = s.group && (i + 1 >= p.stepCount || p.steps[i + 1].group != s.group);
        bool last = i + 1 == p.stepCount;
        if ((last || lastInGroup) && s.afterS) return Err::IgnoredRest;
    }
    for (int g = 0; g < p.groupCount; g++) {
        const Group& grp = p.groups[g];
        if (grp.repeats == 1 && grp.betweenRepeatsS) return Err::IgnoredRest;
        int last = p.stepCount - 1;
        while (last >= 0 && p.steps[last].group != g + 1) last--;
        if (last == p.stepCount - 1 && grp.afterS) return Err::IgnoredRest;
    }
    if (countEfforts(p) > MAX_EFFORTS) return Err::TooManyEfforts;
    return Err::Ok;
}

// Clears every recovery that could never play so the saved form is canonical. Does not change
// anything validateProgram() would otherwise reject.
inline void normalizeProgram(Program& p) {
    if (p.stepCount > MAX_STEPS) p.stepCount = MAX_STEPS;
    if (p.groupCount > MAX_GROUPS) p.groupCount = MAX_GROUPS;
    for (int i = 0; i < p.stepCount; i++) {
        Step& s = p.steps[i];
        if (s.repeats == 1) s.betweenRepeatsS = 0;
        if (s.exercise.secondary.metric == Metric::None) s.exercise.secondary = Goal{};
        bool lastInGroup = s.group && (i + 1 >= p.stepCount || p.steps[i + 1].group != s.group);
        if (i + 1 == p.stepCount || lastInGroup) s.afterS = 0;
    }
    for (int g = 0; g < p.groupCount; g++) {
        Group& grp = p.groups[g];
        if (grp.repeats == 1) grp.betweenRepeatsS = 0;
        int last = p.stepCount - 1;
        while (last >= 0 && p.steps[last].group != g + 1) last--;
        if (last == p.stepCount - 1) grp.afterS = 0;
    }
}

enum class Recovery : uint8_t {
    None = 0,         // final effort: nothing follows
    BetweenRepeats,   // before the next repeat of the same step or group
    BeforeNextStep,   // before a different step
};

// One scored effort in play order.
struct PlannedEffort {
    uint8_t step = 0;          // index into Program::steps
    uint8_t repeat = 1;        // 1-based repeat of the step
    uint8_t repeats = 1;
    uint8_t groupRepeat = 0;   // 1-based repeat of the group, 0 when the step is not grouped
    uint8_t groupRepeats = 0;
    Recovery recovery = Recovery::None;
    uint16_t recoveryS = 0;    // timed recovery after this effort; 0 means switch at once
};

// Expands a valid program into its efforts in play order. Returns the count, or -1 when the
// program does not fit in cap entries (nothing is written then).
inline int plan(const Program& p, PlannedEffort* out, int cap) {
    int total = countEfforts(p);
    if (total > cap) return -1;
    int n = 0;
    int s = 0;
    while (s < p.stepCount) {
        int first, end;
        stepSpan(p, s, first, end);
        int g = p.steps[s].group;
        const Group* grp = (g >= 1 && g <= p.groupCount) ? &p.groups[g - 1] : nullptr;
        int reps = grp ? grp->repeats : 1;
        for (int gr = 1; gr <= reps; gr++) {
            for (int st = first; st < end; st++) {
                const Step& step = p.steps[st];
                for (int r = 1; r <= step.repeats; r++) {
                    PlannedEffort& e = out[n++];
                    e.step = (uint8_t)st;
                    e.repeat = (uint8_t)r;
                    e.repeats = step.repeats;
                    e.groupRepeat = grp ? (uint8_t)gr : 0;
                    e.groupRepeats = grp ? grp->repeats : 0;
                    if (r < step.repeats) {
                        e.recovery = Recovery::BetweenRepeats;
                        e.recoveryS = step.betweenRepeatsS;
                    } else if (st < end - 1) {
                        e.recovery = Recovery::BeforeNextStep;
                        e.recoveryS = step.afterS;
                    } else if (grp && gr < reps) {
                        e.recovery = Recovery::BetweenRepeats;
                        e.recoveryS = grp->betweenRepeatsS;
                    } else if (end < p.stepCount) {
                        e.recovery = Recovery::BeforeNextStep;
                        e.recoveryS = grp ? grp->afterS : step.afterS;
                    } else {
                        e.recovery = Recovery::None;
                        e.recoveryS = 0;
                    }
                }
            }
        }
        s = end;
    }
    return n;
}

// ---- Editing. Each returns false and leaves the program untouched when it cannot apply. ----

// A program that starts a single exercise once.
inline Program singleProgram(const Exercise& e, int leadIn = DEFAULT_LEAD_IN) {
    Program p;
    setName(p.name, e.name);
    p.leadIn = (uint8_t)leadIn;
    p.stepCount = 1;
    p.steps[0].exercise = e;
    return p;
}

// Inserts a copy of the exercise at position at (0..stepCount). A position strictly inside a
// group joins that group; any other position is ungrouped unless intoGroup names an adjacent
// group (the position must touch it).
inline bool insertStep(Program& p, int at, const Exercise& e, int intoGroup = 0) {
    if (p.stepCount >= MAX_STEPS || at < 0 || at > p.stepCount) return false;
    int inside = (at > 0 && at < p.stepCount && p.steps[at - 1].group && p.steps[at - 1].group == p.steps[at].group)
                     ? p.steps[at].group : 0;
    int group = inside;
    if (intoGroup) {
        if (intoGroup < 1 || intoGroup > p.groupCount || (inside && inside != intoGroup)) return false;
        bool touches = (at > 0 && p.steps[at - 1].group == intoGroup) ||
                       (at < p.stepCount && p.steps[at].group == intoGroup);
        if (!touches) return false;
        group = intoGroup;
    }
    for (int i = p.stepCount; i > at; i--) p.steps[i] = p.steps[i - 1];
    p.steps[at] = Step{};
    p.steps[at].exercise = e;
    p.steps[at].group = (uint8_t)group;
    p.stepCount++;
    normalizeProgram(p);
    return true;
}

inline void dropGroup(Program& p, int g) {  // g is 1-based; its steps must already be moved out
    for (int i = g; i < p.groupCount; i++) p.groups[i - 1] = p.groups[i];
    p.groups[p.groupCount - 1] = Group{};
    p.groupCount--;
    for (int i = 0; i < p.stepCount; i++)
        if (p.steps[i].group > g) p.steps[i].group--;
}

inline bool removeStep(Program& p, int index) {
    if (index < 0 || index >= p.stepCount) return false;
    int g = p.steps[index].group;
    int first, end;
    stepSpan(p, index, first, end);
    bool emptied = g && end - first == 1;
    for (int i = index; i < p.stepCount - 1; i++) p.steps[i] = p.steps[i + 1];
    p.steps[p.stepCount - 1] = Step{};
    p.stepCount--;
    if (emptied) dropGroup(p, g);
    normalizeProgram(p);
    return true;
}

// Inserts a copy of the step right after it, in the same group.
inline bool duplicateStep(Program& p, int index) {
    if (index < 0 || index >= p.stepCount || p.stepCount >= MAX_STEPS) return false;
    Step copy = p.steps[index];
    for (int i = p.stepCount; i > index + 1; i--) p.steps[i] = p.steps[i - 1];
    p.steps[index + 1] = copy;
    p.stepCount++;
    normalizeProgram(p);
    return true;
}

// Swaps a step with its neighbour (delta -1 or +1). Group membership belongs to the position,
// so a step moved across a group edge joins or leaves that group and groups stay contiguous.
inline bool moveStep(Program& p, int index, int delta) {
    int other = index + delta;
    if ((delta != 1 && delta != -1) || index < 0 || index >= p.stepCount || other < 0 || other >= p.stepCount)
        return false;
    uint8_t ga = p.steps[index].group, gb = p.steps[other].group;
    Step t = p.steps[index];
    p.steps[index] = p.steps[other];
    p.steps[other] = t;
    p.steps[index].group = ga;
    p.steps[other].group = gb;
    normalizeProgram(p);
    return true;
}

// Joins count neighbouring ungrouped steps into a new group that repeats repeats times.
inline bool groupSteps(Program& p, int first, int count, int repeats) {
    if (p.groupCount >= MAX_GROUPS || count < 1 || first < 0 || first + count > p.stepCount ||
        repeats < 1 || repeats > MAX_REPEATS)
        return false;
    for (int i = first; i < first + count; i++)
        if (p.steps[i].group) return false;
    int number = 1;
    for (int i = 0; i < first; i++)
        if (p.steps[i].group >= number) number = p.steps[i].group + 1;
    for (int g = p.groupCount; g >= number; g--) p.groups[g] = p.groups[g - 1];
    for (int i = 0; i < p.stepCount; i++)
        if (p.steps[i].group >= number) p.steps[i].group++;
    p.groups[number - 1] = Group{};
    p.groups[number - 1].repeats = (uint8_t)repeats;
    p.groups[number - 1].afterS = p.steps[first + count - 1].afterS;
    p.steps[first + count - 1].afterS = 0;
    p.groupCount++;
    for (int i = first; i < first + count; i++) p.steps[i].group = (uint8_t)number;
    normalizeProgram(p);
    return true;
}

// Dissolves group g (1-based); its steps stay in place as ungrouped steps.
inline bool ungroup(Program& p, int g) {
    if (g < 1 || g > p.groupCount) return false;
    int last = -1;
    for (int i = 0; i < p.stepCount; i++)
        if (p.steps[i].group == g) {
            p.steps[i].group = 0;
            last = i;
        }
    if (last >= 0) p.steps[last].afterS = p.groups[g - 1].afterS;
    dropGroup(p, g);
    normalizeProgram(p);
    return true;
}

}  // namespace training
