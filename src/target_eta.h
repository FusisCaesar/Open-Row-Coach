#pragma once

#include <stdint.h>

// Stroke-latched time-to-target / start / finish (TTT / TTS / TTF) and projected race finish time.
// Updating once per stroke from the smoothed stroke split keeps the tile quiet and avoids the
// within-stroke GPS speed oscillation that makes live d / v.speed twitchy.
struct TargetEta {
    bool valid = false;
    float etaS = -1;     // remaining time to target/start/finish, s (< 0 = unknown)
    float finishS = -1;  // projected total finish time (elapsed + TTF) during a course run, s (< 0 = none)

    bool lastCourse = false;
    bool lastToFinish = false;
    int lastId = -1;
    uint32_t lastStrokes = 0;

    constexpr void clear() {
        valid = false;
        etaS = -1;
        finishS = -1;
    }

    constexpr void update(bool course, bool toFinish, int id, uint32_t strokes, float distanceM, float splitS,
                          bool running, float elapsedS) {
        if (course != lastCourse || toFinish != lastToFinish || id != lastId) {
            clear();
            lastCourse = course;
            lastToFinish = toFinish;
            lastId = id;
        }
        if (distanceM < 0 || splitS <= 0) {
            clear();
            lastStrokes = strokes;
            return;
        }
        if (!valid || strokes != lastStrokes) {
            lastStrokes = strokes;
            etaS = distanceM * splitS / 500.0f;
            finishS = (course && toFinish && running && elapsedS > 0) ? (elapsedS + etaS) : -1;
            valid = true;
        }
    }
};
