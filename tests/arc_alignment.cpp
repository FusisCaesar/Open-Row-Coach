// Compile with C++17 -fsyntax-only. No Arduino or hardware required.
#include "../src/arc_alignment.h"

using oars::ArcCentre;
using oars::CrewCentre;

constexpr ArcCentre rowing(float mid, float halfArc = 45) {
    ArcCentre s;
    for (int i = 0; i < 3; ++i) s.add(mid + halfArc, mid - halfArc, 1);
    return s;
}

constexpr bool displacedCrew() {
    // Representative S0047 offsets. The second stick is a half turn out.
    ArcCentre a = rowing(35), b = rowing(-178, 38), c = rowing(5), d = rowing(3);
    CrewCentre crew;
    crew.include(a, true);
    crew.include(b, true);
    crew.include(c, true);
    crew.include(d, true);
    crew.include(rowing(-20), false);
    return 80 + crew.shift(a) == 49 && -10 + crew.shift(a) == -41 &&
           -140 + crew.shift(b) == 42 && -216 + crew.shift(b) == -34 &&
           c.middle + crew.shift(c) == 4 && d.middle + crew.shift(d) == 4;
}

constexpr bool learning() {
    ArcCentre s;
    s.add(4, -5, 1);
    s.add(90, -50, 1);
    s.add(80, -10, 5);
    s.add(80, -10, 0.1f);
    s.add(80, -10, 1);
    s.add(82, -8, 1);
    if (s.ready() || CrewCentre{}.shift(s) != 0) return false;
    s.add(81, -9, 1);
    if (!s.ready() || CrewCentre{}.shift(s) != -36) return false;
    s.add(-130, -220, 1);  // one unusual stroke does not redefine the zero
    s.add(81, -9, 1);
    if (s.middle != 36) return false;
    for (int i = 0; i < 3; ++i) s.add(65, -25, 1);
    return s.middle == 20;
}

constexpr bool manualAndRelearn() {
    ArcCentre s;
    s.zeroHere(-135);
    CrewCentre crew;
    crew.include(rowing(20), true);
    for (int i = 0; i < 5; ++i) s.add(80, -10, 1);
    if (crew.shift(s) != 135) return false;
    s = ArcCentre{};
    if (s.manual || crew.shift(s) != 0) return false;
    s = rowing(-175, 65);
    crew.include(s, true);
    return -110 + crew.shift(s) == 70 && -240 + crew.shift(s) == -60;
}

static_assert(displacedCrew());
static_assert(learning());
static_assert(manualAndRelearn());
