#pragma once

#include "map_data.h"
#include "segments.h"

// Hilversumsch Kanaal. Both courses use the same five targets, in BBR order here.
namespace tromp {

constexpr targets::Position PINS[] = {
    {52.2258320361619, 5.0861511949618805},
    {52.22478786164819, 5.0891895661380975},
    {52.223597599341325, 5.096063487993231},
    {52.219905091297655, 5.1216423932375434},
    {52.220067910198125, 5.123988520656653},
};
constexpr int COUNT = sizeof(PINS) / sizeof(PINS[0]);

constexpr bool coveredBy(const mapdata::FileInfo& map) {
    for (const auto& p : PINS)
        if (p.lat < map.south || p.lat > map.north || p.lon < map.west || p.lon > map.east) return false;
    return true;
}

struct Course {
    const char* name;
    bool reverse;

    constexpr int pin(int i) const { return reverse ? COUNT - 1 - i : i; }

    constexpr bool sameRoute(const segments::Segment& s, const targets::Target* (*get)(int)) const {
        if (s.count != COUNT) return false;
        for (int i = 0; i < COUNT; i++) {
            const auto* t = get(s.point[i]);
            if (!t || !PINS[pin(i)].matches(*t)) return false;
        }
        return true;
    }
};

constexpr Course BBR{"Tromp - BBR", false};
constexpr Course RBB{"Tromp - RBB", true};

}  // namespace tromp
