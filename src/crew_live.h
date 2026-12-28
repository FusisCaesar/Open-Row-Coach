#pragma once

#include "oar_boats.h"
#include "rowing_shell.h"

namespace crewlive {

constexpr int CX = 640, CY = 282;
constexpr int HULL_END = 274;
constexpr int BUTTON_Y = 496, BUTTON_W = 216, BUTTON_H = 60;
constexpr int FLIP_X = 8, ALIGN_X = 1056;

// TROMP silhouette, from the curved neck to the raked tip. Each station
// gives distance back from the tip and the two edges across the shaft.
struct Section {
    float back, bow, stern;
};
constexpr Section BLADE[] = {
    {4.40f, -0.23f, 0.16f}, {4.18f, -0.26f, 0.29f}, {4.00f, -0.29f, 0.44f},
    {3.90f, -0.31f, 0.54f}, {3.81f, -0.32f, 0.68f}, {3.56f, -0.36f, 1.17f},
    {2.15f, -0.54f, 1.32f}, {0.79f, -0.64f, 1.26f}, {0.34f, -0.73f, 1.21f},
    {0.30f, -0.71f, 1.20f}, {0.02f,  1.11f, 1.17f}, {0.00f,  1.15f, 1.15f},
};

constexpr int UNKNOWN_ROLL = 181;
constexpr int rollKey(float degrees) {
    // Missing values (including NaN while learning square) must not look
    // like a measured edge-on blade. Quantize to the display's resolution.
    return degrees >= -180 && degrees <= 180
        ? static_cast<int>(degrees + (degrees < 0 ? -0.5f : 0.5f)) : UNKNOWN_ROLL;
}

// A sine projection barely changes near flat. Use the current packet's
// signed angle directly so the start of squaring is visible immediately.
constexpr float bladeFace(int roll) {
    if (roll == UNKNOWN_ROLL) return 1;
    return (roll > 90 ? 180-roll : roll < -90 ? -180-roll : roll) / 90.0f;
}

struct Edges { float bow, stern; };
constexpr Edges projectBlade(Section s, int scale, float face) {
    float width = face < 0 ? -face : face;
    float mid = (s.bow + s.stern) * scale * face / 2;
    float half = (s.stern - s.bow) * scale * width / 2 + 2 * (1 - width);
    return {mid - half, mid + half};
}

struct Axis { float x, y; };
constexpr float sweepRadians(float degrees) { return degrees * (3.14159265f / 180); }

// Distance to the visible shaft and blade, not the row under the finger.
constexpr float distanceSq(Axis axis, int dx, int dy, int length) {
    float along = dx*axis.x + dy*axis.y;
    along = along < 0 ? 0 : along > length ? length : along;
    float x = dx - along*axis.x, y = dy - along*axis.y;
    return x*x + y*y;
}

constexpr bool hitButton(int left, int x, int y) {
    return x >= left && x < left + BUTTON_W && y >= BUTTON_Y && y < BUTTON_Y + BUTTON_H;
}

// Work in bow-up boat coordinates. Rotate the entire rig, not the sensor
// assignments or the early/late axis. Seat indices always start at the bow.
struct Layout {
    int count = 0;
    int stern;
    const oars::Boat& boat;
    bool sweep, mirrored, timing;

    constexpr Layout(const oars::View& v, bool bowUp)
        : stern(bowUp ? 1 : -1),
          boat(oars::BOATS[!v.custom && v.boat < oars::BOAT_COUNT ? v.boat : 0]),
          sweep(boat.seats && !boat.sculling), mirrored(v.mirrored), timing(v.paired > 1) {
        count = boat.seats;
        // Legacy or mixed crews can have gaps. Preserve the physical spacing
        // even if only the last seat has a sensor, or a radio drops out.
        for (int i = 0; i < oars::MAX_SEATS; ++i)
            if (v.seat[i].paired && i >= count) count = i + 1;
    }
    constexpr int direction(oars::Side blade) const {
        return blade == oars::Side::Port ? -stern : stern;
    }
    constexpr oars::Side blade(int seat, oars::Side side) const {
        if (side != oars::Side::Single) return side;
        // A custom Single carries no side. Keep its traditional neutral
        // starboard presentation rather than inferring a rig from its lid.
        return sweep ? boat.blade(seat, mirrored) : side;
    }
    // Fit the whole rig, not a separate arc in each seat row. Reserve
    // roughly two seat pitches beyond each end lock for a full swing.
    // The scale is independent of the live angles and of radio dropouts.
    constexpr int pitch() const { return 2 * (272 / (count + 3)); }
    constexpr int y(int seat) const { return CY + stern * ((2 * seat + 1 - count) * pitch() / 2); }
    constexpr bool compact() const { return pitch() < 80; }
    constexpr int numberY(int seat) const { return y(seat) - stern * (pitch()/4); }
    constexpr int outerSeat() const { return count ? (count - 1) * pitch() / 2 : 0; }
    constexpr int length() const { return 272 - outerSeat(); }
    constexpr int lock() const { return (length()*42 + 50)/100; }
    constexpr int inboard() const { return lock() + lock()/5; }
    constexpr int bladeScale() const { return (length()+7)/14; }
    constexpr int hullHalf() const { return lock()/5 + 11; }

    // From the lock to the blade. A positive angle is the handle towards the
    // stern, as at the catch, so the blade is then towards the bow.
    Axis axis(oars::Side side, float degrees) const {
        const float a = sweepRadians(degrees);
        return {direction(side)*cosf(a), -stern*sinf(a)};
    }

    constexpr rowing::Shell hull() const {
        return {CX, CY, stern, HULL_END, hullHalf(), outerSeat()};
    }

    constexpr int seatAt(const oars::View& v, int x, int py) const {
        int dx = x < CX ? CX - x : x - CX;
        int hit = -1, offline = -1;
        float best = 22*22;
        for (int i = 0; i < count; ++i) {
            const auto& seat = v.seat[i];
            if (!seat.paired) continue;
            int dy = py - y(i);
            bool row = dy >= -pitch()/2 && dy < pitch()/2;
            if (dx <= hullHalf() || (timing && dx >= 408)) {
                if (row) return i;
                continue;
            }
            for (int k = 0; k < (seat.sculling ? 2 : 1); ++k) {
                auto side = seat.sculling ? (k ? oars::Side::Starboard : oars::Side::Port) : oars::Side::Single;
                auto position = blade(i, side);
                const auto& own = seat.sculling ? (k ? seat.starboard : seat.port)
                                                : static_cast<const oars::SensorView&>(seat);
                const auto& sensor = (seat.sculling && !own.paired)
                                         ? (k ? seat.port : seat.starboard)
                                         : own;
                if (!sensor.paired) continue;
                int rel = x - (CX + direction(position)*lock());
                if (!sensor.online) {
                    if (row && (x-CX)*direction(position) > 0 && (dx <= lock()+18 || dx >= 240)) offline = i;
                    continue;
                }
                float d = distanceSq(axis(position, sensor.fanDeg), rel, dy, length());
                if (d <= best) {
                    best = d;
                    hit = i;
                }
            }
        }
        return hit < 0 ? offline : hit;
    }
};

}  // namespace crewlive
