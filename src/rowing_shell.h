#pragma once

#include <initializer_list>
#include <stdint.h>

namespace rowing {

struct ShellColors {
    uint16_t shaft, rail, deck, number, inactive;
};
inline constexpr ShellColors SHELL_DAY   {0x11A8, 0x530E, 0xEF7E, 0x0925, 0x63B0};
inline constexpr ShellColors SHELL_NIGHT {0xC65A, 0x8492, 0x10E4, 0xFFFF, 0x9535};

// Shared by the live crew and the setup diagram. Along the keel, positive
// distances point aft; the screen's seat spacing determines the taper.
struct Shell {
    int x, y, stern, halfLength, halfBeam, outerSeat;

    constexpr int halfWidthAt(int distance) const {
        int flat = outerSeat > 14 ? outerSeat - 14 : 0;
        int t = (distance < 0 ? -distance : distance) - flat;
        if (t <= 0) return halfBeam;
        int run = halfLength - flat;
        int tip = distance < 0 ? 1 : 7;
        return halfBeam - (halfBeam - tip) * t * t / (run * run);
    }

    template<class Canvas>
    void draw(Canvas& c, const ShellColors& colors) const {
        for (int t = -halfLength; t <= halfLength; ++t) {
            int w = halfWidthAt(t), row = y + stern*t;
            c.drawFastHLine(x-w, row, 2*w+1, colors.rail);
            if (w > 2 && t < halfLength-2)
                c.drawFastHLine(x-w+2, row, 2*w-3, colors.deck);
        }
        int start = outerSeat + 56, end = halfLength - 28;
        if (end - start > 10) {
            for (int dir : {-1, 1})
                c.drawWideLine(x, y+dir*start, x, y+dir*end, 1, colors.rail);
        }
    }

    template<class Canvas>
    void divider(Canvas& c, int row, uint16_t color) const {
        int w = halfWidthAt((row-y)*stern);
        for (int dir : {-1, 1})
            c.drawWideLine(x+dir*(w-8), row, x+dir*w, row, 1, color);
    }

    template<class Canvas>
    void rigger(Canvas& c, int lockX, int row, int span, uint16_t color) const {
        int dir = lockX < x ? -1 : 1;
        for (int dy : {-span, span/2}) {
            int rail = halfWidthAt((row-y)*stern + dy);
            c.drawWideLine(x+dir*rail, row+stern*dy, lockX, row, 1.2f, color);
        }
    }
};

}  // namespace rowing
