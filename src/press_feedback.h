#pragma once

#include <stdint.h>

namespace press {

// In content coordinates (below the status bar). Visual only: the existing
// click, hold and confirmation handlers still decide what a press does.
struct Feedback {
    static constexpr uint32_t FLASH_MS = 135;
    int x = 0, y = 0;
    uint32_t releasedAt = 0;
    bool held = false, visible = false;

    constexpr bool hit(int left, int top, int width, int height) const {
        return visible && x >= left && x < left + width && y >= top && y < top + height;
    }

    constexpr bool cancel() {
        bool changed = visible;
        visible = held = false;
        return changed;
    }

    // Return true only on a visual transition, not every frame of a hold.
    constexpr bool update(uint32_t now, int px, int py, bool down, bool clicked, bool dragging) {
        if (dragging) return cancel();
        if (down || clicked) {
            if (down && held) return false;
            x = px;
            y = py;
            visible = true;
            held = down;
            if (clicked) releasedAt = now;
            return true;
        }
        if (held || (visible && now - releasedAt >= FLASH_MS)) return cancel();
        return false;
    }
};

inline Feedback touch;
constexpr uint16_t INK = 0x09eb, AQUA = 0x4e9c;

// Two contrasting edges stay visible on both themes, active buttons and
// red confirmation states without recolouring the button's contents.
template <class Canvas>
void outline(Canvas& cv, int x, int y, int w, int h, int radius, int offsetY = 0, int offsetX = 0) {
    if (!touch.hit(x + offsetX, y + offsetY, w, h)) return;
    for (int i = 0; i < 6; ++i) {
        bool outer = i < 3;
        cv.drawRoundRect(x + i, y + i, w - 2*i, h - 2*i, radius - i, outer == touch.held ? INK : AQUA);
    }
}

}  // namespace press
