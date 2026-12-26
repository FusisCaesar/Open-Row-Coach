#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "training.h"
#include "training_types.h"

// Text and guidance rules of the Training screens, with no Arduino, display or translation, so
// the host tests cover them. The screens pass the translated words in; this only builds numbers.
// Values are fixed point as in training_types.h: tenths for split, rate and metres per stroke,
// whole beats per minute for heart rate.
namespace training {
namespace fmt {

// "2:08" or, when tenths matter, "2:08.5". Seconds above 99:59 are clamped.
inline void splitText(char* out, size_t n, int tenths, bool exact) {
    if (tenths < 0) tenths = 0;
    if (tenths > 99 * 600 + 599) tenths = 99 * 600 + 599;
    int whole = tenths / 10, t = tenths % 10;
    if (exact || t) snprintf(out, n, "%d:%02d.%d", whole / 60, whole % 60, t);
    else snprintf(out, n, "%d:%02d", whole / 60, whole % 60);
}

// One reading or target edge. exact keeps the decimal that a target leaves out when it is zero.
inline void valueText(char* out, size_t n, Metric m, int v, bool exact) {
    switch (m) {
        case Metric::Split500: splitText(out, n, v, exact); break;
        case Metric::Rate:
        case Metric::MetresPerStroke:
            if (exact || v % 10) snprintf(out, n, "%d.%d", v / 10, v % 10);
            else snprintf(out, n, "%d", v / 10);
            break;
        case Metric::HeartRate: snprintf(out, n, "%d", v); break;
        default: snprintf(out, n, "--"); break;
    }
}

inline const char* unit(Metric m) {
    switch (m) {
        case Metric::Split500: return "/500 m";
        case Metric::Rate: return "spm";
        case Metric::MetresPerStroke: return "m/stroke";
        case Metric::HeartRate: return "bpm";
        default: return "";
    }
}

// "2:00-2:05", "24-26", or one value when both edges are equal.
inline void rangeText(char* out, size_t n, Metric m, int lo, int hi) {
    char a[16], b[16];
    valueText(a, sizeof(a), m, lo, false);
    valueText(b, sizeof(b), m, hi, false);
    if (lo == hi) snprintf(out, n, "%s", a);
    else snprintf(out, n, "%s-%s", a, b);
}

// "m:ss", or "h:mm:ss" from one hour.
inline void clockText(char* out, size_t n, double seconds) {
    if (seconds < 0) seconds = 0;
    int s = (int)(seconds + 0.0001);
    if (s >= 3600) snprintf(out, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

// A length as set in the editor: "500 m", "20 strokes", "5:00".
inline void lengthText(char* out, size_t n, LengthType t, uint32_t length, const char* strokesWord) {
    switch (t) {
        case LengthType::Metres: snprintf(out, n, "%lu m", (unsigned long)length); break;
        case LengthType::Strokes: snprintf(out, n, "%lu %s", (unsigned long)length, strokesWord); break;
        case LengthType::Seconds: clockText(out, n, (double)length); break;
        default: snprintf(out, n, "--"); break;
    }
}

// Whole seconds as "90 s" or "2:00" from two minutes up.
inline void restText(char* out, size_t n, int seconds) {
    if (seconds >= 120 || (seconds >= 60 && seconds % 60 == 0)) clockText(out, n, seconds);
    else snprintf(out, n, "%d s", seconds);
}

enum class Judge : uint8_t { NoData = 0, InRange, TooLow, TooHigh };

// Where a live reading stands against a target range. Zero or less is no reading. For a split,
// TooHigh is a slower boat, so the cue is "speed up"; for the other metrics it is "lower it".
inline Judge judge(const Goal& g, int value) {
    if (g.metric == Metric::None || value <= 0) return Judge::NoData;
    if (value < g.lo) return Judge::TooLow;
    if (value > g.hi) return Judge::TooHigh;
    return Judge::InRange;
}

enum class Cue : uint8_t {
    None = 0,
    InRange,     // hold it
    SpeedUp,     // split too slow
    EaseOff,     // split too fast, or heart rate too high
    RaiseRate,
    LowerRate,
    LengthenStroke,  // metres per stroke too short
    ShortenStroke,   // too long
    PushHarder,      // heart rate too low
};

inline Cue cue(Metric m, Judge j) {
    if (j == Judge::NoData) return Cue::None;
    if (j == Judge::InRange) return Cue::InRange;
    bool high = j == Judge::TooHigh;
    switch (m) {
        case Metric::Split500: return high ? Cue::SpeedUp : Cue::EaseOff;
        case Metric::Rate: return high ? Cue::LowerRate : Cue::RaiseRate;
        case Metric::MetresPerStroke: return high ? Cue::ShortenStroke : Cue::LengthenStroke;
        case Metric::HeartRate: return high ? Cue::EaseOff : Cue::PushHarder;
        default: return Cue::None;
    }
}

// Live reading of a goal's metric from what the display shows now: split in s/500 m, rate in
// spm, last stroke in metres, heart rate in bpm. 0 when there is none.
inline int liveValue(Metric m, float splitS, float rate, float dps, int hr) {
    switch (m) {
        case Metric::Split500: return splitS > 0 && splitS < 600 ? (int)(splitS * 10.0f + 0.5f) : 0;
        case Metric::Rate: return rate > 0 ? (int)(rate * 10.0f + 0.5f) : 0;
        case Metric::MetresPerStroke: return dps > 0 ? (int)(dps * 10.0f + 0.5f) : 0;
        case Metric::HeartRate: return hr > 0 ? hr : 0;
        default: return 0;
    }
}

// Remaining amount of the effort under way, as the big number: rounded up so that it never
// shows 0 m, 0 strokes or 0:00 while some is left.
inline int remainingWhole(LengthType t, double remaining) {
    (void)t;
    if (remaining < 0) return 0;
    return (int)(remaining + 0.999);
}

// Lead-in countdown as the rower reads it: a digit 5..1 while waiting, GO NEXT at 0.
inline bool goNext(int countdown) { return countdown <= 0; }

struct Words {
    const char* avg;
    const char* inRange;
    const char* none;  // shown when a goal has no valid reading
};

// "24-26 spm | 25.1 avg | 85% in range", or "24-26 spm | no data". A separator that is plain
// ASCII because the display fonts have no middle dot.
inline void resultLine(char* out, size_t n, const GoalResult& g, const Words& w) {
    char range[32], avg[16];
    rangeText(range, sizeof(range), g.metric, g.lo, g.hi);
    if (!g.available) {
        snprintf(out, n, "%s %s | %s", range, unit(g.metric), w.none);
        return;
    }
    valueText(avg, sizeof(avg), g.metric, g.average, true);
    snprintf(out, n, "%s %s | %s %s | %d%% %s", range, unit(g.metric), avg, w.avg, (int)g.percentInRange, w.inRange);
}

}  // namespace fmt
}  // namespace training
