// Compile with C++17 -fsyntax-only. Visual state must never delay input.
#include "../src/press_feedback.h"

using press::Feedback;

constexpr bool typing() {
    Feedback f;
    if (!f.update(10, 50, 120, true, false, false) || !f.held) return false;
    if (!f.hit(50, 120, 112, 68) || f.hit(51, 120, 112, 68)) return false;
    if (f.update(35, 51, 121, true, false, false)) return false; // no repaint on jitter
    if (!f.update(55, 51, 121, false, true, false) || f.held || !f.visible) return false;
    if (f.update(70, 0, 0, false, false, false)) return false;
    // A new key replaces the previous flash immediately, including a repeated letter.
    if (!f.update(75, 51, 121, true, false, false) || !f.held) return false;
    if (!f.update(90, 51, 121, false, true, false)) return false;
    if (!f.update(120, 170, 120, true, false, false)) return false;
    if (f.hit(50, 120, 112, 68) || !f.hit(170, 120, 112, 68)) return false;
    if (!f.update(130, 170, 120, false, true, false)) return false;
    return f.update(130 + Feedback::FLASH_MS, 0, 0, false, false, false) && !f.visible;
}

constexpr bool cancellation() {
    Feedback f;
    f.update(1, 10, 20, true, false, false);
    if (!f.update(25, 10, 35, true, false, true) || f.visible) return false;
    if (f.update(40, 10, 50, true, false, true)) return false;
    f.update(80, 10, 20, true, false, false);
    if (!f.update(2000, 10, 20, false, false, false) || f.visible) return false;
    f.update(2010, 10, 20, false, true, false);
    return f.cancel() && !f.hit(0, 0, 100, 100);
}

constexpr bool wrap() {
    Feedback f;
    f.update(0xfffffff0u, 100, 600, false, true, false);
    if (f.update(4, 0, 0, false, false, false) || !f.hit(8, 572, 240, 84)) return false;
    return f.update(Feedback::FLASH_MS, 0, 0, false, false, false) && !f.visible;
}

static_assert(typing() && cancellation() && wrap());
