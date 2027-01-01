#pragma once

// One in-flight gesture. Preserve a brief contact through a slow redraw without
// replaying repeated taps on the page that opens next. Caller holds the bus lock.
template <class Detail>
struct StartupTouch {
    Detail down{}, latest{};
    bool pending = false;
    bool released = false;
    bool tracking = false;

    constexpr void sample(Detail point) {
        if (released) return;
        if (point.wasPressed()) {
            tracking = true;
            down = point;
            pending = true;
        }
        if (!tracking) return;
        latest = point;
        released = point.wasReleased();
        if (released) tracking = false;
    }

    constexpr Detail take() {
        if (pending) {
            pending = false;
            return down;
        }
        Detail result = latest;
        if (released) {
            released = false;
            latest = {};
        }
        return result;
    }
};
