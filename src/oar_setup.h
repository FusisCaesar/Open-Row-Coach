#pragma once

#include "oar_boats.h"
#include "rowing_shell.h"

namespace oarsetup {
using oars::Side;

// A sculling seat also exposes a combined reading. Never list that as
// another stick, or use it to decide whether both oars are active.
struct Entry {
    int seat;
    Side side;
    const oars::SensorView* sensor;
};

struct List {
    Entry rows[oars::MAX_SENSORS]{};
    int count = 0, active = 0;

    constexpr explicit List(const oars::View& v) {
        for (int i = 0; i < oars::MAX_SEATS; ++i) {
            const auto& s = v.seat[i];
            if (s.sculling) {
                add(i, Side::Port, s.port);
                add(i, Side::Starboard, s.starboard);
            } else add(i, Side::Single, s);
        }
    }
    constexpr const Entry* find(uint16_t id) const {
        for (int i = 0; i < count; ++i)
            if (rows[i].sensor->id == id) return &rows[i];
        return nullptr;
    }

private:
    constexpr void add(int seat, Side side, const oars::SensorView& s) {
        if (!s.paired || !s.id || count == oars::MAX_SENSORS) return;
        rows[count++] = {seat, side, &s};
        if (s.online) ++active;
    }
};

// Map physical blade positions to the existing sensor protocol. Sweep
// records one Single per seat even when the boat is rigged in reverse.
struct Position {
    int seat;
    Side blade, side;
    constexpr const oars::SensorView& sensor(const oars::View& v) const {
        const auto& s = v.seat[seat];
        if (side == Side::Single) return s;
        return side == Side::Port ? s.port : s.starboard;
    }
};

constexpr Position position(const oars::Boat& boat, bool mirror, int i) {
    Side blade = boat.bladeAt(i, mirror);
    return {boat.seatAt(i), blade, boat.sculling ? blade : Side::Single};
}

// The hull stays between the two sensor columns (x=728..916). Make the
// whole seat area tappable, without overlapping rows even on an eight.
constexpr int HULL = 822;
constexpr int COX_Y = 508;
constexpr int seatY(int count, int seat) {
    int pitch = count == 8 ? 54 : count == 5 ? 88 : count == 4 ? 110 : 142;
    return 274 + (2*seat - count + 1)*pitch/2;
}
constexpr rowing::Shell setupHull(int count) {
    // Leave room for the bow label above and the cox below the card rows.
    int outer = (seatY(count, count-1) - seatY(count, 0))/2;
    return {HULL, 293, 1, 255, 27, outer};
}
constexpr int seatHitHalf(int count) { return count == 8 ? 27 : 44; }
constexpr int seatAt(int count, int x, int y) {
    if (x < HULL-74 || x >= HULL+74) return -1;
    int half = seatHitHalf(count);
    for (int i = 0; i < count; ++i) {
        int dy = y - seatY(count, i);
        if (dy >= -half && dy < half) return i;
    }
    return -1;
}

// Side colours identify physical oars, never radio status. A reassigned
// lid can differ from the side of the boat where it currently sits.
constexpr uint16_t PORT_RED = 0xB926, STARBOARD_GREEN = 0x0369;
constexpr uint16_t sideColor(Side side, uint16_t neutral) {
    return side == Side::Port ? PORT_RED : side == Side::Starboard ? STARBOARD_GREEN : neutral;
}
constexpr Side lidSide(const oars::SensorView& sensor) {
    return sensor.lid[1] == 'P' ? Side::Port : sensor.lid[1] == 'S' ? Side::Starboard : Side::Single;
}

// Only an unattended start in the remembered mode may skip the overview.
// Touching anywhere stops the timer, even if the user later returns to it.
struct AutoContinue {
    bool enabled = false;
    uint32_t since = 0;
    constexpr uint32_t secondsLeft(uint32_t now) const {
        uint32_t elapsed = now - since;
        return elapsed >= 8000 ? 0 : (8000 - elapsed + 999) / 1000;
    }
};
}  // namespace oarsetup
