#pragma once

#include <stdint.h>

namespace oarmenu {

constexpr uint8_t rates[] = {20, 30, 40};
constexpr uint8_t rateCount = sizeof(rates) / sizeof(rates[0]);

constexpr uint8_t rateIndex(uint8_t hz) {
    for (uint8_t i = 0; i < rateCount; ++i)
        if (rates[i] == hz) return i;
    return 0;  // default for a new stick or invalid saved value
}

// One advertising interval unit is 625 us. The controller adds jitter;
// these are nominal broadcast rates, not guaranteed reception rates.
constexpr uint16_t interval(uint8_t hz) { return (1600 + hz / 2) / hz; }

struct BroadcastClock {
    uint32_t last = 0;
    unsigned phase = 0;

    // Keep the fractional remainder (30 Hz alternates 33 and 34 ms).
    // Never send a burst of old pages after a stall or a charging break.
    constexpr bool due(uint32_t now, uint8_t hz) {
        uint32_t elapsed = now - last;
        last = now;
        phase += (elapsed >= 1000 ? 1000 : elapsed) * hz;
        if (phase < 1000) return false;
        phase %= 1000;
        return true;
    }
};

struct Menu {
    enum Action { None, ApplyRate, Shutdown, TogglePage, StartCal, StopCal, DeleteCal, ForgetTab };
    static constexpr uint8_t Calibration = rateCount, Power = Calibration + 1, Unlink = Power + 1, Back = Unlink + 1;
    static constexpr uint32_t doubleMs = 450;
    bool open = false, confirming = false;
    uint8_t selected = 0;
    bool firstClick = false;
    uint32_t firstMs = 0;
    Action firstCal = None;

    constexpr void close() { open = confirming = firstClick = false; }

    // Wait for the double-click window to expire before moving the highlight.
    // The second short release selects the original item, never the next one.
    constexpr Action updateA(uint32_t now, uint8_t hz, bool clicked, Action cal = None, bool linked = false) {
        if (firstClick && now - firstMs > doubleMs) {
            firstClick = false;
            if (confirming) confirming = false;
            else if (open) {
                selected = (selected + 1) % (Back + 1);
                if (selected == Calibration && cal == None) selected = Power;
                if (selected == Unlink && !linked) selected = Back;
            }
        }
        if (!clicked) return None;
        if (!firstClick) {
            firstClick = true;
            firstMs = now;
            firstCal = cal;
            return None;
        }
        firstClick = false;
        if (!open) {
            selected = rateIndex(hz);
            open = true;
        } else if (selected == Calibration) {
            // Automatic recording or a USB command may change the choice
            // between clicks. Never apply a different action to the same pair.
            if (cal != firstCal) {
                confirming = false;
                return None;
            }
            if (confirming) {
                confirming = false;
                // The USB tool might have cleared the recording in the meantime.
                // Stay here so Start is available immediately after deletion.
                return cal == DeleteCal ? DeleteCal : None;
            }
            if (cal == DeleteCal) confirming = true;
            else if (cal == StartCal || cal == StopCal) {
                close();
                return cal;
            }
        } else if (selected == Unlink) {
            if (!linked) close();
            else if (confirming) {
                close();
                return ForgetTab;
            } else confirming = true;
        } else if (confirming && selected == Power) {
            close();
            return Shutdown;
        } else if (selected == Power) {
            confirming = true;
        } else {
            close();
            if (selected < rateCount) return ApplyRate;
        }
        return None;
    }

    constexpr Action clickB() {
        if (open) return None;
        firstClick = false;
        return TogglePage;
    }
};

}  // namespace oarmenu
