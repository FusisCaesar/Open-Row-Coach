#include "../src/oar_assignments.h"
#include "../src/oar_strokes.h"

using namespace oars;

constexpr bool assignments() {
    Assignments map;
    // Old s0..s7 entries have no side. A saved stick can be either scull.
    int old = map.assign(7, Side::Single, 0x1234);
    if (old < 0 || !map.setMode(7, Side::Starboard) || map.index(7, Side::Starboard) != old) return false;
    if (map.assign(7, Side::Port, 0x1234) >= 0 || map.assign(7, Side::Single, 0x2222) >= 0) return false;
    if (map.assign(7, Side::Port, 0x2222) < 0 || !map.both(7) || map.setMode(7, Side::Single)) return false;
    for (uint16_t i = 0; i < 6; ++i)
        if (map.assign(i, Side::Single, 10 + i) < 0) return false;
    if (map.assign(6, Side::Single, 16) >= 0 || !map.valid() || map.index(7, Side::Starboard) != old) return false;

    Assignments restored = map;
    if (!restored.valid() || !restored.both(7)) return false;
    restored.slots[old] = {};
    if (!restored.setMode(7, Side::Single) || restored.index(7, Side::Single) != restored.find(0x2222)) return false;
    if (restored.assign(6, Side::Single, 16) != old) return false;
    restored.slots[old].seat = 99;
    return !restored.valid();
}

constexpr bool strokes() {
    StrokeHistory s;
    SeatStroke p{1000000, 2000000, 50, -30, 2};
    SeatStroke b{1040000, 2140000, 56, -36, 0};
    s.add(b, Side::Starboard, true, 2200);
    if (s.nearest(p.catchUs) || !s.active(2200)) return false;
    s.add(p, Side::Port, true, 2300);
    const auto* q = s.nearest(p.catchUs);
    if (s.strokeTotal != 1 || !q || q->fallback || q->catchUs != 1020000 || q->finishUs != 2070000) return false;
    if (q->catchDeg != 53 || q->finishDeg != -33 || q->recoveryS != 2 || s.nearest(q->catchUs + MATCH_US)) return false;

    p.catchUs += 3000000;
    p.finishUs += 3000000;
    s.add(p, Side::Port, true, 5100);
    s.expire(5100 + PARTNER_WAIT_MS - 1);
    if (s.strokeTotal != 1) return false;
    s.expire(5100 + PARTNER_WAIT_MS);
    if (s.strokeTotal != 2 || !s.nearest(p.catchUs)->fallback) return false;
    b.catchUs += 3000000;
    b.finishUs += 3000000;
    s.add(b, Side::Starboard, true, 6300);
    if (s.strokeTotal != 2 || s.nearest(p.catchUs)->catchUs != p.catchUs) return false;

    // More than one history window, in either order; no unmatched samples reused.
    for (int i = 0; i < RING + 2; ++i) {
        p.catchUs += 3000000;
        p.finishUs += 3000000;
        b.catchUs += 3000000;
        b.finishUs += 3000000;
        s.add(p, Side::Port, true, 8200 + i * 3000);
        s.add(b, Side::Starboard, true, 8300 + i * 3000);
        if (s.strokeTotal != i + 3 || s.nearest(p.catchUs)->fallback) return false;
    }
    if (s.nearest(1000000)) return false;
    StrokeHistory solo;
    solo.add(b, Side::Starboard, false, 100);
    return solo.strokeTotal == 1 && !solo.nearest(b.catchUs)->fallback && !solo.active(100 + REF_ACTIVE_MS);
}

constexpr bool pairedQuad() {
    Assignments m;
    for (int i = 0; i < 4; ++i) {
        if (!m.setMode(i, Side::Port)) return false;
        m.assign(i, Side::Port, (uint16_t)(2 * i + 1));
        m.assign(i, Side::Starboard, (uint16_t)(2 * i + 2));
        if (!m.both(i)) return false;
    }
    return m.valid() && m.find(0) < 0;
}

static_assert(assignments());
static_assert(strokes());
static_assert(pairedQuad());
