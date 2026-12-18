#pragma once

#include <stdint.h>

namespace ui {

// A saved course selection is for navigation. Only an explicit, one-use
// confirmation on this approach may turn a crossing into a recording.
struct RaceStart {
    static constexpr float OFFER_M = 100;
    static constexpr float LEAVE_M = 125;
    static constexpr uint32_t TIMEOUT_MS = 5 * 60 * 1000;

    int offered = -1;
    int skipped = -1;
    int armed = -1;
    uint32_t armedAt = 0;

    constexpr void offer(int candidate) {
        offered = armed < 0 && candidate != skipped ? candidate : -1;
    }

    constexpr void skip() {
        skipped = armed >= 0 ? armed : offered;
        offered = armed = -1;
    }

    constexpr bool confirm(float metresBefore, uint32_t now) {
        if (offered < 0 || !(metresBefore >= 0 && metresBefore <= OFFER_M)) return false;
        armed = offered;
        offered = -1;
        armedAt = now;
        return true;
    }

    constexpr bool consume(int selected, bool eligible, bool crossed, uint32_t now) {
        if (armed < 0) return false;
        if (!eligible || selected != armed || now - armedAt >= TIMEOUT_MS) {
            armed = -1;
            return false;
        }
        if (!crossed) return false;
        armed = -1;
        return true;
    }
};

}  // namespace ui
