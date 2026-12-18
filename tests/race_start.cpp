// Compile with C++17 -fsyntax-only. No GPS or display required.
#include "../src/race_start.h"

using ui::RaceStart;

constexpr bool explicitAndOnce() {
    RaceStart s;
    // A persisted selection, an unacknowledged notification and a stale tap
    // after crossing the line must never start a recording.
    if (s.consume(3, true, true, 0) || s.confirm(20, 1)) return false;
    s.offer(3);
    if (s.consume(3, true, true, 2) || s.confirm(-1, 3) || s.confirm(101, 4)) return false;
    if (!s.confirm(100, 5) || s.offered >= 0) return false;
    s.offer(4);
    if (s.offered >= 0 || s.consume(3, true, false, 6)) return false;
    return s.consume(3, true, true, 7) && !s.consume(3, true, true, 8);
}

constexpr bool skipAndCancel() {
    RaceStart s;
    s.offer(1);
    s.skip();
    s.offer(1);
    if (s.offered >= 0 || s.confirm(30, 0)) return false;
    s.offer(2);
    if (!s.confirm(30, 1)) return false;
    s.skip();
    return s.skipped == 2 && !s.consume(2, true, true, 2);
}

constexpr bool invalidated() {
    RaceStart s;
    s.offer(1);
    if (!s.confirm(65, 100) || s.consume(2, true, true, 110) || s.armed >= 0) return false;
    s.offer(1);
    // GPS loss, leaving the start area, editing, or starting a manual session.
    if (!s.confirm(65, 120) || s.consume(1, false, true, 130) || s.consume(1, true, true, 140)) return false;
    s.offer(1);
    if (!s.confirm(10, 0xfffffff0u) || !s.consume(1, true, true, 100)) return false;
    s.offer(1);
    return s.confirm(10, 0) && !s.consume(1, true, true, RaceStart::TIMEOUT_MS) && s.armed < 0;
}

static_assert(explicitAndOnce());
static_assert(skipAndCancel());
static_assert(invalidated());
