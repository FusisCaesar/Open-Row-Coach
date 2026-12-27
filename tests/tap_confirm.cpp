// Compile with C++17 -fsyntax-only. No display, Arduino or clock required.
#include "../src/tap_confirm.h"

using ui::Action;
using ui::TapConfirm;

constexpr bool tap(TapConfirm& pending, Action button, uint32_t now, uint32_t id = 0) {
    auto previous = pending.take();
    return pending.confirm(previous, button, now, id);
}

constexpr bool confirmOnce(Action button) {
    TapConfirm p;
    if (tap(p, button, 100) || !p.armed(button, 4099)) return false;
    if (!tap(p, button, 4099) || p.armed(button, 4099)) return false;
    if (tap(p, button, 4200) || p.armed(button, 8200)) return false;
    return !tap(p, button, 8200) && tap(p, button, 8300);
}

constexpr bool rightTargetOnly() {
    TapConfirm p;
    if (tap(p, Action::Zero, 10, 0x18157)) return false;
    if (tap(p, Action::Zero, 20, 0x28157)) return false;  // different seat
    if (tap(p, Action::Zero, 30, 0x2436C)) return false;  // replacement stick
    if (!tap(p, Action::Zero, 40, 0x2436C)) return false;
    if (tap(p, Action::Stop, 50, 47) || tap(p, Action::Stop, 60, 48)) return false;
    p.take();  // unrelated tap, e.g. LAP
    if (tap(p, Action::Stop, 70, 48)) return false;
    if (tap(p, Action::Restart, 80) || tap(p, Action::PowerOff, 90)) return false;
    if (tap(p, Action::Reinstall, 91) || tap(p, Action::Rollback, 92)) return false;
    p = {};  // screen changed
    return !tap(p, Action::PowerOff, 100);
}

constexpr bool clockWrap() {
    TapConfirm p;
    return !tap(p, Action::Reset, UINT32_MAX - 100) && tap(p, Action::Reset, 20) &&
           !tap(p, Action::Reset, UINT32_MAX - 100) && !tap(p, Action::Reset, 3900);
}

static_assert(confirmOnce(Action::Stop) && confirmOnce(Action::Reset) && confirmOnce(Action::Zero));
static_assert(confirmOnce(Action::ClearEfficiency) && confirmOnce(Action::ClearStroke));
static_assert(confirmOnce(Action::WifiSetup) && confirmOnce(Action::Restart) && confirmOnce(Action::PowerOff));
static_assert(confirmOnce(Action::Reinstall) && confirmOnce(Action::Rollback));
static_assert(rightTargetOnly() && clockWrap());
