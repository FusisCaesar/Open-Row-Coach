#include "../src/oar_boats.h"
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

constexpr bool guidedSetup() {
    Assignments m;
    if (m.addOar(-1, Side::Port, 1) || m.addOar(8, Side::Port, 1) || m.addOar(0, Side::Port, 0)) return false;
    if (!m.addOar(0, Side::Single, 1)) return false;
    int slot = m.find(1);
    if (m.addOar(0, Side::Single, 2) || m.addOar(1, Side::Starboard, 1) || m.sculling[1]) return false;
    if (!m.addOar(0, Side::Port, 2) || m.index(0, Side::Starboard) != slot || !m.both(0)) return false;
    if (m.addOar(0, Side::Starboard, 3) || !m.addOar(1, Side::Starboard, 3)) return false;
    if (m.addOar(1, Side::Single, 4) || m.addOar(1, Side::Starboard, 4) || !m.addOar(1, Side::Port, 4)) return false;
    for (uint16_t i = 5; i <= 8; ++i)
        if (!m.addOar(i-3, Side::Single, i)) return false;
    return !m.addOar(7, Side::Port, 9) && !m.sculling[7] && m.valid();
}
static_assert(guidedSetup());

constexpr bool boatChanges() {
    Assignments quad;
    for (uint16_t i = 0; i < 4; ++i)
        if (!quad.addOar(i, Side::Port, 2*i+1) || !quad.addOar(i, Side::Starboard, 2*i+2)) return false;
    Fleet f;
    f.importLegacy(quad);
    if (f.selected != 4 || !f.valid() || f.select(-1) || f.select(BOAT_COUNT)) return false;
    if (!f.select(11) || !f.current().both(3)) return false;  // C4x+ has the same seats
    if (!f.select(17) || f.current().find(1) >= 0 || f.mirrored()) return false;  // 8+
    for (uint16_t i = 0; i < 8; ++i)
        if (!f.current().addOar(i, Side::Single, i+1)) return false;
    if (!f.select(17, true) || !f.mirrored() || !f.select(2) || f.mirrored()) return false;
    if (!f.current().sculling[0] || !f.current().sculling[1] || !f.current().addOar(1, Side::Port, 8)) return false;
    Fleet restored = f;
    if (!restored.valid() || !restored.select(4) || restored.current().index(3, Side::Starboard) != 7) return false;
    if (!restored.select(17) || !restored.mirrored() || restored.current().index(7, Side::Single) != 7) return false;
    if (!restored.select(2) || restored.current().index(1, Side::Port) != 0) return false;
    restored.selected = 255;
    return !restored.valid();
}
static_assert(boatChanges());

constexpr bool customMapping() {
    Assignments mixed;
    Fleet f;
    f.importLegacy(mixed);
    if (f.selected || !mixed.addOar(7, Side::Single, 12) || !mixed.addOar(0, Side::Port, 13)) return false;
    f.importLegacy(mixed);
    if (f.selected || f.boat().fits(f.current()) || !f.select(1) || !f.select(0)) return false;
    return f.current().index(7, Side::Single) == 0 && f.current().index(0, Side::Port) == 1;
}
static_assert(customMapping());

constexpr Fleet savedQuad() {
    Fleet f;
    f.select(4);
    // Pair out of order so slot order cannot be mistaken for seat order.
    for (int i = 3; i >= 0; --i) {
        f.current().assign(i, Side::Starboard, 10*i+2);
        f.current().assign(i, Side::Port, 10*i+1);
    }
    return f;
}

constexpr bool reuseAwakePair() {
    Fleet f = savedQuad();
    SensorPool pool;
    pool.refresh(f);
    pool.observe(1, 100);  // sleeping bow sensor
    pool.observe(21, 1900);
    pool.observe(22, 1990);
    pool.observe(999, 2000);  // a nearby club member's stick
    if (pool.count != 8 || !f.select(1) || pool.fill(f, 2000) != 2) return false;
    const auto& single = f.current();
    if (single.find(21) != single.index(0, Side::Port) ||
        single.find(22) != single.index(0, Side::Starboard) || single.find(999) >= 0) return false;
    pool.refresh(f);
    if (pool.count != 8 || !f.select(14) || pool.fill(f, 2100) != 2) return false;
    if (f.current().find(22) != f.current().index(0, Side::Single) ||
        f.current().find(21) != f.current().index(1, Side::Single)) return false;
    // The original quad, including slot order, must survive the round trip.
    if (!f.select(4) || pool.fill(f, 2200) != 0) return false;
    for (int i = 0; i < MAX_SENSORS; ++i)
        if (f.current().slots[i].id != savedQuad().current().slots[i].id) return false;
    return f.valid();
}
static_assert(reuseAwakePair());

constexpr bool growAndPreserve() {
    Fleet f = savedQuad();
    SensorPool pool;
    pool.refresh(f);
    if (!f.select(1) || pool.fill(f, 500) != 2 || !f.current().both(0) ||
        f.current().find(1) < 0 || f.current().find(2) < 0) return false;
    pool.refresh(f);
    // A stick not in the currently selected single is still eligible.
    pool.observe(32, 750);
    if (!f.select(2)) return false;
    int fixed = f.current().assign(1, Side::Starboard, 91);
    if (fixed < 0 || pool.fill(f, 820) != 3 || f.current().find(91) != fixed ||
        f.current().find(32) < 0 || !f.current().both(0) || !f.current().both(1)) return false;
    if (pool.fill(f, 830) || !f.valid()) return false;
    pool.refresh(f);
    // C5x has ten positions, but at most eight distinct sticks can be used.
    if (!f.select(12) || pool.fill(f, 900) != MAX_SENSORS || f.current().find(0) >= 0) return false;
    return f.valid();
}
static_assert(growAndPreserve());

constexpr bool reuseSweep() {
    Fleet f;
    f.select(14, true);  // reversed pair: port at the bow
    f.current().assign(0, Side::Single, 41);
    f.current().assign(1, Side::Single, 42);
    SensorPool pool;
    pool.refresh(f);
    if (!f.select(1) || pool.fill(f, 100) != 2 ||
        f.current().find(41) != f.current().index(0, Side::Port) ||
        f.current().find(42) != f.current().index(0, Side::Starboard)) return false;
    if (!f.select(17) || pool.fill(f, 150) != 2 || !f.current().valid()) return false;
    if (!f.select(0) || pool.fill(f, 160) != 0) return false;  // no automatic edits to custom boats
    return f.valid();
}
static_assert(reuseSweep());

static_assert(sizeof(FleetV1) == 362, "Keep the existing fleet1 preferences readable");

constexpr bool chooseOrder() {
    Fleet original = savedQuad();
    SensorPool pool;
    pool.refresh(original);
    pool.observe(21, 100);
    pool.observe(22, 110);
    BoatPlan plan;
    if (!plan.prepare(original, pool, 1, Distribution::SeatOrder, 200) || plan.reused != 2) return false;
    if (plan.fleet.current().find(1) != plan.fleet.current().index(0, Side::Port) ||
        plan.fleet.current().find(2) != plan.fleet.current().index(0, Side::Starboard)) return false;
    if (!plan.prepare(original, pool, 1, Distribution::ActiveFirst, 200)) return false;
    if (original.selected != 4 || original.layouts[1].find(21) >= 0) return false;  // preview is reversible
    if (plan.fleet.current().find(21) != plan.fleet.current().index(0, Side::Port) ||
        plan.fleet.current().find(22) != plan.fleet.current().index(0, Side::Starboard)) return false;
    Fleet selected = plan.fleet;
    pool.refresh(selected);
    SensorView sensor{};
    pool.describe(21, sensor, 200);
    if (!sensor.online || sensor.lid[0] != '3' || sensor.lid[1] != 'P' || sensor.lid[2]) return false;
    pool.describe(22, sensor, 200);
    if (sensor.lid[0] != '3' || sensor.lid[1] != 'S') return false;
    // The already full single can be rearranged without deleting a stick.
    if (!plan.prepare(selected, pool, 1, Distribution::SeatOrder, 200)) return false;
    return plan.fleet.current().find(1) >= 0 && plan.fleet.current().find(2) >= 0 &&
           plan.fleet.layouts[4].find(21) == original.layouts[4].find(21) && plan.fleet.valid();
}
static_assert(chooseOrder());

constexpr bool migrateShuffledBoat() {
    // The previous release has already placed the two awake Seat 3 sticks
    // in Seat 1 of a smaller boat. Only the quad still matches the lids.
    FleetV1 saved = savedQuad();
    saved.select(2);
    saved.current().assign(0, Side::Port, 21);
    saved.current().assign(0, Side::Starboard, 22);
    saved.current().assign(1, Side::Port, 91);  // unique, manually assigned
    Fleet f;
    f.importV1(saved);
    SensorPool pool;
    pool.refresh(f);
    BoatPlan plan;
    if (!plan.prepare(f, pool, 2, Distribution::SeatOrder, 50)) return false;
    const auto& result = plan.fleet.current();
    if (result.find(1) < 0 || result.find(2) < 0 || result.find(91) != result.index(1, Side::Port)) return false;
    if (plan.fleet.copy(2, result.find(91))) return false;
    // Manually replacing a reused sensor makes the new assignment permanent.
    Assignments edited = result;
    int k = edited.find(1);
    edited.slots[k].id = 92;
    f = plan.fleet;
    f.replaceCurrent(edited);
    if (f.copy(2, k)) return false;
    pool.refresh(f);
    pool.observe(21, 90);
    return plan.prepare(f, pool, 2, Distribution::ActiveFirst, 100) &&
           plan.fleet.current().find(92) == k && plan.fleet.valid();
}
static_assert(migrateShuffledBoat());
