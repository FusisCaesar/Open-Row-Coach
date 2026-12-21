#pragma once

#include "oars.h"

namespace oars {

constexpr int RING = 8;
constexpr int64_t MATCH_US = 600000;
constexpr uint32_t PARTNER_WAIT_MS = 900;  // allow a delayed blade page on the other stick
constexpr uint32_t REF_ACTIVE_MS = 6000;

// Times here are already on the OpenRowCoach clock. Stick stroke counters are unrelated.
struct SeatStroke {
    int64_t catchUs = 0, finishUs = 0;
    float catchDeg = 0, finishDeg = 0, recoveryS = 0;
    uint32_t seenMs = 0;
    Side first = Side::Single;
    bool used = false, waiting = false, fallback = false;
    bool resolved = false, groupDone = false;
};

struct StrokeHistory {
    SeatStroke ring[RING]{};
    int head = 0, strokeTotal = 0;
    uint32_t lastStrokeMs = 0;
    int64_t lastCatchUs = 0;

    constexpr bool active(uint32_t nowMs) const {
        if (strokeTotal && nowMs - lastStrokeMs < REF_ACTIVE_MS) return true;
        // Reserve the reference while the first stroke waits for its partner.
        for (const auto& r : ring)
            if (r.waiting && nowMs - r.seenMs < PARTNER_WAIT_MS) return true;
        return false;
    }

    constexpr const SeatStroke* nearest(int64_t catchUs) const {
        const SeatStroke* best = nullptr;
        int64_t limit = MATCH_US;
        for (const auto& q : ring) {
            if (!q.used || q.waiting) continue;
            int64_t d = q.catchUs - catchUs;
            if (d < 0) d = -d;
            if (d < limit) {
                best = &q;
                limit = d;
            }
        }
        return best;
    }

    constexpr void finish(SeatStroke& r, uint32_t nowMs) {
        r.waiting = false;
        r.seenMs = lastStrokeMs = nowMs;
        if (r.catchUs > lastCatchUs) lastCatchUs = r.catchUs;
        ++strokeTotal;
    }

    constexpr void expire(uint32_t nowMs) {
        for (auto& r : ring) {
            if (!r.waiting || nowMs - r.seenMs < PARTNER_WAIT_MS) continue;
            r.fallback = true;
            finish(r, nowMs);
        }
    }

    constexpr void add(SeatStroke sample, Side side, bool paired, uint32_t nowMs) {
        if (paired) {
            expire(nowMs);
            SeatStroke* partner = nullptr;
            int64_t limit = MATCH_US;
            for (auto& r : ring) {
                if ((!r.waiting && !r.fallback) || r.first == side) continue;
                int64_t d = sample.catchUs - r.catchUs;
                if (d < 0) d = -d;
                if (d < limit) {
                    partner = &r;
                    limit = d;
                }
            }
            if (partner) {
                // A late raw report is still logged, but cannot add a second crew stroke.
                if (partner->fallback) return;
                auto& r = *partner;
                r.catchUs = (r.catchUs + sample.catchUs) / 2;
                r.finishUs = (r.finishUs + sample.finishUs) / 2;
                r.catchDeg = (r.catchDeg + sample.catchDeg) / 2;
                r.finishDeg = (r.finishDeg + sample.finishDeg) / 2;
                if (sample.recoveryS > 0)
                    r.recoveryS = r.recoveryS > 0 ? (r.recoveryS + sample.recoveryS) / 2 : sample.recoveryS;
                finish(r, nowMs);
                return;
            }
        }
        auto& r = ring[head];
        head = (head + 1) % RING;
        r = sample;
        r.used = true;
        r.first = side;
        r.seenMs = nowMs;
        r.waiting = paired;
        if (!paired) finish(r, nowMs);
    }
};

}  // namespace oars
