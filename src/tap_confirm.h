#pragma once

#include <stdint.h>

namespace ui {

enum class Action { None, Stop, Reset, ClearEfficiency, ClearStroke, Zero, WifiSetup, Restart, PowerOff,
                    Reinstall, Rollback };

// One pending button for the whole touchscreen. Each tap consumes the old
// request, even if it lands on empty space or an unrelated single-tap button.
struct TapConfirm {
    Action action = Action::None;
    uint32_t target = 0;
    uint32_t since = 0;

    constexpr bool armed(Action button, uint32_t now, uint32_t id = 0) const {
        return action == button && target == id && now - since < 4000;
    }

    constexpr TapConfirm take() {
        TapConfirm previous = *this;
        *this = {};
        return previous;
    }

    constexpr bool confirm(const TapConfirm& previous, Action button, uint32_t now, uint32_t id = 0) {
        if (previous.armed(button, now, id)) return true;
        *this = {button, id, now};
        return false;
    }
};

}  // namespace ui
