// C++17 -fsyntax-only: menu visibility, remote shortcuts, and both arrows.
#include "../src/navigation.h"

using namespace navigation;

constexpr bool check(Screens screens, const Screen* expected, int count) {
    Screen tiles[MAX_TILES]{};
    if (screens.menu(tiles) != count + 1 || tiles[count] != Screen::Settings) return false;
    if (screens.inCycle(Screen::Settings) || screens.enabled(Screen::Gps)) return false;
    for (int i = 0; i < count; ++i) {
        if (tiles[i] != expected[i] || !screens.inCycle(expected[i])) return false;
        if (screens.step(expected[i], 1) != expected[(i + 1) % count]) return false;
        if (screens.step(expected[i], -1) != expected[(i + count - 1) % count]) return false;
    }
    return true;
}

constexpr Screen standard[] = {Screen::Home, Screen::Map, Screen::Sessions};
constexpr Screen solo[] = {Screen::Home, Screen::Map, Screen::Efficiency, Screen::Stroke,
                           Screen::Plot, Screen::Sessions};
constexpr Screen crew[] = {Screen::Home, Screen::Map, Screen::Efficiency, Screen::Stroke,
                           Screen::Crew, Screen::Plot, Screen::Sessions};
static_assert(check({false, false}, standard, 3));
static_assert(check({false, true}, standard, 3));
static_assert(check({true, false}, solo, 6));
static_assert(check({true, true}, crew, 7));
static_assert(!Screens{false, true}.enabled(Screen::Stroke));  // remote triple-long shortcut
static_assert(Screens{true, false}.enabled(Screen::Stroke));
