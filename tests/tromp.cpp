// Compile with C++17 -fsyntax-only. No Arduino or hardware required.
#include "../src/tromp.h"

// Saved points rounded to six decimals, with an unrelated target and non-sequential IDs.
constexpr targets::Target saved[] = {
    {"Other", 52.330000, 4.905000},
    {"T4", 52.219905, 5.121642},
    {"T1", 52.225832, 5.086151},
    {"T3", 52.223598, 5.096063},
    {"T2", 52.224788, 5.089190},
    {"T5", 52.220068, 5.123989},
};

constexpr const targets::Target* lookup(int i) { return i >= 0 && i < 6 ? &saved[i] : nullptr; }

constexpr bool directions() {
    int16_t out[] = {2, 4, 3, 1, 5};
    int16_t back[] = {5, 1, 3, 4, 2};
    segments::Segment a{"Renamed", 5, out}, b{"Return", 5, back};
    if (!tromp::BBR.sameRoute(a, lookup) || !tromp::RBB.sameRoute(b, lookup)) return false;
    if (tromp::BBR.sameRoute(b, lookup) || tromp::RBB.sameRoute(a, lookup)) return false;
    out[2] = 0;
    if (tromp::BBR.sameRoute(a, lookup)) return false;
    out[2] = -1;
    return !tromp::BBR.sameRoute(a, lookup);
}

constexpr bool coverage() {
    mapdata::FileInfo map{"", "Tromp", 0, 52.215739, 5.032350, 52.253270, 5.146505, false};
    if (!tromp::coveredBy(map)) return false;
    map.east = 5.122;
    return !tromp::coveredBy(map);
}

static_assert(tromp::COUNT == 5);
static_assert(directions());
static_assert(coverage());
