// C++17 -fsyntax-only: menu visibility, remote shortcuts, and both arrows.
#include "../src/navigation.h"

using namespace navigation;

constexpr bool check(Screens screens, const Screen* expected, int count) {
    Screen tiles[MAX_TILES]{};
    if (screens.menu(tiles) != count + 2 || tiles[count] != Screen::Training || tiles[count + 1] != Screen::Settings)
        return false;
    if (screens.inCycle(Screen::Settings) || screens.inCycle(Screen::Training) || screens.enabled(Screen::Gps)) return false;
    if (!screens.enabled(Screen::Training) || screens.step(Screen::Training, 1) != expected[0]) return false;
    if (screens.step(Screen::Training, -1) != expected[count - 1]) return false;
    if (screens.step(Screen::Settings, 1) != expected[0] || screens.step(Screen::Settings, -1) != expected[count - 1])
        return false;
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
#ifdef OPENROWCOACH_DEMO
// The browser demo (demo/) leaves Sessions and Settings out of the overview and the arrows.
constexpr bool demoMenu() {
    Screen tiles[MAX_TILES]{};
    int n = Screens{true, true}.menu(tiles);
    for (int i = 0; i < n; ++i)
        if (tiles[i] == Screen::Sessions || tiles[i] == Screen::Settings) return false;
    return n == 7 && Screens{true, true}.step(Screen::Plot, 1) == Screen::Home;
}
static_assert(demoMenu());
static_assert(!Screens{true, true}.enabled(Screen::Sessions) && !Screens{true, true}.enabled(Screen::Settings));
#else
static_assert(check({false, false}, standard, 3));
static_assert(check({false, true}, standard, 3));
static_assert(check({true, false}, solo, 6));
static_assert(check({true, true}, crew, 7));
#endif
static_assert(!Screens{false, true}.enabled(Screen::Stroke));  // remote triple-long shortcut
static_assert(Screens{true, false}.enabled(Screen::Stroke));

// The overview fits up to nine tiles in two rows above the quick settings.
constexpr bool fitsTwoRows() {
    for (int count = 1; count <= MAX_TILES; ++count) {
        int columns = menuColumns(count);
        if ((count + columns - 1) / columns > MENU_ROWS) return false;
    }
    return true;
}
static_assert(MAX_TILES == 9);
static_assert(fitsTwoRows());
static_assert(menuColumns(5) == 4 && menuColumns(8) == 4 && menuColumns(9) == 5);  // earlier layouts unchanged
static_assert(Screens{false, false}.enabled(Screen::Training) && Screens{true, true}.enabled(Screen::Training));
