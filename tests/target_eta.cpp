// Compile with C++17 -fsyntax-only. No display or GPS needed.
#include "../src/target_eta.h"

constexpr bool approx(float a, float b) {
    float d = a - b;
    return d >= -0.01f && d <= 0.01f;
}

constexpr bool latchesPerStroke() {
    TargetEta e;
    // First valid sample initializes immediately.
    e.update(true, false, 0, 10, 500.0f, 120.0f, false, 0.0f);
    if (!e.valid || !approx(e.etaS, 120.0f) || e.finishS >= 0) return false;

    // Between strokes, distance/split changes must not twitch the displayed value.
    e.update(true, false, 0, 10, 480.0f, 115.0f, false, 0.0f);
    if (!e.valid || !approx(e.etaS, 120.0f) || e.finishS >= 0) return false;

    // Next stroke updates the value.
    e.update(true, false, 0, 11, 450.0f, 120.0f, false, 0.0f);
    if (!e.valid || !approx(e.etaS, 108.0f) || e.finishS >= 0) return false;

    // Stopping rowing (split == 0) clears immediately.
    e.update(true, false, 0, 11, 440.0f, 0.0f, false, 0.0f);
    return !e.valid && e.etaS < 0 && e.finishS < 0;
}

constexpr bool ttfAndExpectedFinish() {
    TargetEta e;
    // Crossing start line into TTF while running: computes both TTF and expected finish result.
    e.update(true, true, 1, 20, 1500.0f, 120.0f, true, 120.0f);
    if (!e.valid || !approx(e.etaS, 360.0f) || !approx(e.finishS, 480.0f)) return false;

    // Same stroke: stays latched even as elapsed and GPS distance tick.
    e.update(true, true, 1, 20, 1495.0f, 120.0f, true, 121.0f);
    if (!approx(e.etaS, 360.0f) || !approx(e.finishS, 480.0f)) return false;

    // Next stroke: updates both TTF and expected finish result.
    e.update(true, true, 1, 21, 1490.0f, 110.0f, true, 122.0f);
    if (!approx(e.etaS, 327.8f) || !approx(e.finishS, 449.8f)) return false;

    // Switching segment resets immediately even on the same stroke count.
    e.update(true, true, 2, 21, 1000.0f, 120.0f, true, 122.0f);
    if (!approx(e.etaS, 240.0f) || !approx(e.finishS, 362.0f)) return false;

    // Plain target (TTT, not a course) does not report a race finish result.
    e.update(false, true, 0, 22, 1000.0f, 120.0f, true, 200.0f);
    return e.valid && approx(e.etaS, 240.0f) && e.finishS < 0;
}

static_assert(latchesPerStroke());
static_assert(ttfAndExpectedFinish());
