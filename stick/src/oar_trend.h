#pragma once

#include <stdint.h>

namespace oarbat {

// M5PM1 has no current sensor. Estimate average net cell current from the
// change in voltage-derived charge over five minutes, including screen sleep.
// Compare 30 s averages to reduce noise. Never span a USB transition or gap.
struct Trend {
    struct Point { uint32_t time; int mv, pct; };
    Point samples[11] = {};
    int count = 0, sumMv = 0, sumPct = 0, reads = 0;
    uint32_t start = 0, last = 0;
    bool usb = false;

    constexpr void add(uint32_t now, bool powered, int mv, int pct) {
        if (powered != usb || now - last > 5000 || !mv) *this = {};
        usb = powered;
        last = now;
        if (!mv) return;
        if (!reads) start = now;
        sumMv += mv;
        sumPct += pct;
        ++reads;
        if (now - start < 28000) return;  // 15 samples at 2 s intervals
        if (count == 11) {
            for (int i = 1; i < count; ++i) samples[i - 1] = samples[i];
            --count;
        }
        samples[count++] = {now, (sumMv + reads / 2) / reads, (sumPct + reads / 2) / reads};
        sumMv = sumPct = reads = 0;
    }

    constexpr int deltaMv() const { return count < 2 ? 0 : samples[count - 1].mv - samples[0].mv; }
    constexpr uint32_t seconds() const {
        return count < 2 ? 0 : (samples[count - 1].time - samples[0].time) / 1000;
    }

    constexpr bool estimate(int& ma) const {
        if (count < 11) return false;
        int change = samples[count - 1].pct - samples[0].pct;
        // A single percentage point is within rounding and voltage noise.
        if (change > -2 && change < 2) return false;
        if (!usb && change > 0) return false;  // cell voltage can rebound when the display sleeps
        ma = change * 250 * 36 / (int)seconds();  // nominal 250 mAh * fraction / hours
        return true;
    }
};

}  // namespace oarbat
