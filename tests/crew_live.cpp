#include "crew_live.h"

using namespace crewlive;
using oars::Side;

constexpr bool checkFeathering() {
    oars::SeatView seat{};
    if (rollKey(seat.port.featherDeg) != UNKNOWN_ROLL) return false;
    // Same sweep, two different blades. A change of roll alone must redraw.
    seat.port.featherDeg = 0;
    seat.starboard.featherDeg = 90;
    if (rollKey(seat.port.featherDeg) != 0 || rollKey(seat.starboard.featherDeg) != 90) return false;
    if (rollKey(-90) != -90 || rollKey(181) != UNKNOWN_ROLL) return false;
    if (bladeFace(-90) != -1 || bladeFace(135) != 0.5f || bladeFace(180) != 0) return false;
    for (auto s : BLADE) {
        auto square = projectBlade(s, 20, 0);
        if (square.bow != -2 || square.stern != 2) return false;
        auto flat = projectBlade(s, 20, 1);
        auto reversed = projectBlade(s, 20, -1);
        if (flat.bow != -reversed.stern || flat.stern != -reversed.bow) return false;
        float err = flat.stern - s.stern*20;
        if (err < -0.001f || err > 0.001f) return false;
    }
    // A 15-degree movement makes the same visible difference starting
    // at either end of the turn, even if the sweep never moves.
    float previous = 4;
    for (int degrees = 15; degrees <= 90; degrees += 15) {
        auto partial = projectBlade(BLADE[6], 10, bladeFace(degrees));
        float width = partial.stern - partial.bow;
        if (width - previous < 2.4f || width - previous > 2.5f) return false;
        previous = width;
    }
    return true;
}

constexpr bool numbersFit(const Layout& rig) {
    const auto hull = rig.hull();
    if (hull.halfWidthAt(-HULL_END) >= hull.halfWidthAt(HULL_END)) return false;
    if (rig.inboard() <= rig.lock() || rig.inboard() >= rig.length()) return false;
    for (int i = 0; i < rig.count; ++i) {
        int half = rig.compact() ? 12 : 18;
        for (int dy : {-half, half}) {
            int t = rig.stern * (rig.numberY(i) + dy - CY);
            if (hull.halfWidthAt(t) < 16) return false;
        }
    }
    return true;
}

constexpr bool checkRigs() {
    for (int b = 1; b < oars::BOAT_COUNT; ++b) {
        const auto& boat = oars::BOATS[b];
        oars::View v{};
        v.boat = b;
        v.paired = boat.seats;
        for (int i = 0; i < boat.seats; ++i) {
            v.seat[i].paired = true;
            v.seat[i].sculling = boat.sculling;
        }
        for (bool reversed : {false, true}) {
            v.mirrored = reversed;
            Layout rower(v, false), passenger(v, true);
            if (!numbersFit(rower) || !numbersFit(passenger)) return false;
            if (rower.count != boat.seats || rower.sweep == boat.sculling) return false;
            if (rower.stern != -1 || passenger.stern != 1) return false;
            for (int n = 0; n < boat.positions(); ++n) {
                int seat = boat.seatAt(n);
                Side expected = boat.bladeAt(n, reversed);
                Side side = boat.sculling ? expected : Side::Single;
                if (rower.blade(seat, side) != expected || passenger.blade(seat, side) != expected) return false;
                if (rower.direction(expected) != (expected == Side::Port ? 1 : -1)) return false;
                if (rower.direction(expected) != -passenger.direction(expected)) return false;
                if (rower.y(seat) + passenger.y(seat) != CY*2) return false;
                if (rower.numberY(seat) + passenger.numberY(seat) != CY*2) return false;
                if (seat && rower.y(seat) >= rower.y(seat-1)) return false;
                for (const auto* rig : {&rower, &passenger}) {
                    int y = rig->y(seat);
                    if (rig->seatAt(v, CX, rig->numberY(seat)) != seat) return false;
                    if (rig->timing && rig->seatAt(v, 116, y) != seat) return false;
                    // Every point of the rigid blade fits a circle about its
                    // lock at *any* angle, even when it crosses a neighbour.
                    int radius = rig->length() + 3;
                    if (y-radius < 0 || y+radius >= 564 || rig->lock()+radius >= 408) return false;
                    for (const auto& section : BLADE) {
                        float along = rig->length() - section.back * rig->bladeScale();
                        if (section.bow > section.stern || along <= 0) return false;
                        for (float edge : {section.bow, section.stern}) {
                            float across = edge * rig->bladeScale();
                            if (along*along + across*across > radius*radius) return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

constexpr bool checkPartialCrew() {
    oars::View v{};
    if (Layout(v, false).seatAt(v, CX, CY) != -1) return false;
    v.boat = 4; // quad, only bow paired
    v.paired = 1;
    v.seat[0].paired = v.seat[0].sculling = true;
    Layout one(v, false);
    if (one.count != 4 || one.timing || one.seatAt(v, CX, one.y(2)) != -1) return false;
    v.custom = true;
    v.paired = 2;
    v.seat[7].paired = true;
    Layout offline(v, false);
    v.seat[7].online = true;
    v.seat[0].starboard.online = true;
    Layout active(v, false);
    return numbersFit(active) && active.count == 8 && !active.sweep && active.timing &&
           active.blade(7, Side::Single) == Side::Single &&
           active.y(0) == offline.y(0) && active.y(7) == offline.y(7) &&
           active.seatAt(v, CX, offline.y(7)) == 7 && active.seatAt(v, CX, offline.y(1)) == -1;
}

static_assert(checkRigs());
static_assert(checkPartialCrew());
static_assert(checkFeathering());
static_assert(sweepRadians(52) > 0.907f && sweepRadians(52) < 0.908f);
static_assert(sweepRadians(-90) < -1.57f && sweepRadians(-90) > -1.58f);
static_assert(distanceSq({0.6f, 0.8f}, 60, 80, 140) < 0.001f);
static_assert(distanceSq({1, 0}, 60, 80, 140) == 6400);
static_assert(distanceSq({1, 0}, 130, 0, 100) == 900);
static_assert(hitButton(FLIP_X, FLIP_X, BUTTON_Y));
static_assert(!hitButton(FLIP_X, FLIP_X + BUTTON_W, BUTTON_Y));
static_assert(!hitButton(ALIGN_X, ALIGN_X, BUTTON_Y + BUTTON_H));

// At the catch the hands are at the stern and the blade towards the bow, on both
// sides and whichever end of the boat is up. At the finish it is the other way.
int main() {
    oars::View v{};
    v.boat = 4;
    for (bool bowUp : {false, true}) {
        Layout rig(v, bowUp);
        const int bow = rig.y(0) - rig.y(3);  // seat 1 is the bow
        for (Side side : {Side::Port, Side::Starboard}) {
            if (rig.axis(side, 50).y * bow <= 0 || rig.axis(side, -30).y * bow >= 0) return 1;
            if (rig.axis(side, 50).x * rig.direction(side) <= 0) return 1;
        }
    }
    return 0;
}
