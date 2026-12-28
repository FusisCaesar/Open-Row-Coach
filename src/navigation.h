#pragma once

#include <stdint.h>

namespace navigation {

enum class Screen : uint8_t {
    Home, Map, Efficiency, Stroke, Crew, Plot, Settings, Sessions,
    Maps, Gps, Targets, Segments, OarSeats, Training
};

// Arrows and remote clicks follow the same order as the overview, minus
// Settings and Training. Detail screens have a Back action instead of joining this list.
constexpr Screen ORDER[] = {Screen::Home, Screen::Map, Screen::Efficiency, Screen::Stroke,
                            Screen::Crew, Screen::Plot, Screen::Sessions, Screen::Training,
                            Screen::Settings};
constexpr int MAX_TILES = sizeof(ORDER) / sizeof(ORDER[0]);

// The browser demo (demo/) has no card to review and no radios to set up, so it leaves these two out.
#ifdef OPENROWCOACH_DEMO
constexpr bool DEMO = true;
#else
constexpr bool DEMO = false;
#endif

struct Screens {
    bool advanced, crewAvailable;

    constexpr bool enabled(Screen screen) const {
        switch (screen) {
            case Screen::Home:
            case Screen::Map:
            case Screen::Training: return true;
            case Screen::Sessions:
            case Screen::Settings: return !DEMO;
            case Screen::Crew: return advanced && crewAvailable;
            case Screen::Efficiency:
            case Screen::Stroke:
            case Screen::Plot: return advanced;
            default: return false;
        }
    }

    constexpr bool inCycle(Screen screen) const {
        return screen != Screen::Settings && screen != Screen::Training && enabled(screen);
    }

    constexpr Screen step(Screen current, int direction) const {
        int i = 0;
        while (i < MAX_TILES && ORDER[i] != current) ++i;
        if (i == MAX_TILES) return Screen::Home;
        for (int n = 0; n < MAX_TILES; ++n) {
            i = (i + (direction < 0 ? -1 : 1) + MAX_TILES) % MAX_TILES;
            if (inCycle(ORDER[i])) return ORDER[i];
        }
        return Screen::Home;
    }

    constexpr int menu(Screen (&tiles)[MAX_TILES]) const {
        int count = 0;
        for (auto screen : ORDER)
            if (enabled(screen)) tiles[count++] = screen;
        return count;
    }
};

// The overview shows its tiles in at most two rows, so more tiles mean more columns.
constexpr int MENU_ROWS = 2;
constexpr int menuColumns(int count) {
    return count <= 4 ? 2 : count <= 8 ? 4 : (count + MENU_ROWS - 1) / MENU_ROWS;
}

}  // namespace navigation
