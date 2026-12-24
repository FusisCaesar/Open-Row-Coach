#pragma once

// Diagnostic-only calculations. Neither the stick's tracker nor the Tab5
// fan alignment is changed by taking a reference or repeating a test.
#include "oars.h"
#include <math.h>

namespace oartest {

enum Step { Water, Across, Square, Ten, Twenty, Rotate, Row, Done };
enum State { Ready, Countdown, Measuring, Captured };
enum Check { Unknown, Pass, Review, Skipped };
constexpr const char* names[] = {"water", "across", "square", "10cm", "20cm", "turns", "rowing"};
constexpr const char* checks[] = {"unknown", "pass", "review", "skip"};
constexpr const char* axes[] = {"+X","-X","+Y","-Y","+Z","-Z"};
constexpr float RAD = 0.01745329252f;
constexpr uint32_t MAX_AGE = 750, WAIT_MS = 3000, HOLD_MS = 2000;

struct Rig {
    // Independent distances from the gate, in centimetres.
    float blade = 177, grip = 84;
};

inline float wrap(float deg) { return remainderf(deg, 360.f); }

inline bool fresh(const oars::Probe& p) {
    return p.id && p.packet.id == p.id && p.ageMs <= 350 && p.diagnosticAgeMs <= MAX_AGE;
}

struct Pose {
    float sweep = NAN, roll = NAN, tilt = NAN;
};

// Sensor frame, not a guessed square position. Choose the signed axis
// pointing along the shaft towards the blade; roll is relative to a fixed
// perpendicular sensor axis. Works even when the tracker has no strokes.
inline Pose pose(const oars::Probe& p, int axis, bool preview = false) {
    if (!fresh(p)) return {};
    int i = axis / 2;
    float sign = axis % 2 ? -1 : 1;
    float x = sign * p.packet.up[i], y = p.packet.up[(i+1)%3], z = p.packet.up[(i+2)%3];
    float cross = hypotf(y,z);
    // Reject steep poses for capture, but let the live view turn further.
    if (cross < 8000 && (!preview || hypotf(x,cross) < 8000)) return {};
    // A vertical shaft still has a tilt, but gravity cannot tell us its roll.
    return {p.sweep, cross < 256 ? NAN : atan2f(sign*y,z)/RAD, atan2f(x,cross)/RAD};
}

struct Reading {
    float turn = NAN, blade = NAN, grip = NAN;
};

inline Reading relative(Pose current, Pose flat, Rig rig) {
    float delta = sinf(current.tilt * RAD) - sinf(flat.tilt * RAD);
    return {fabsf(wrap(current.roll-flat.roll)), rig.blade * delta, -rig.grip * delta};
}

// Display only. Never treat an unreferenced shaft as a measured waterline.
struct LiveView {
    enum Source { Raw, Waterline, Stick } source;
    float tilt, turn, face, blade, grip;
};

inline LiveView liveView(const oars::Probe& p, int axis, Pose flat, Rig rig, float pin, bool reported) {
    // A screen opened before the first diagnostic packet may still be on
    // "stick". Use the live axis until the tracker has learned both angles.
    if (reported && (!fresh(p) || (isfinite(p.tilt) && isfinite(p.feather)))) {
        float slope = sinf(p.tilt * RAD);
        return {LiveView::Stick, p.tilt, p.feather, 90-p.feather,
                pin + rig.blade*slope, pin - rig.grip*slope};
    }
    Pose q = pose(p,axis,true);
    if (!isfinite(flat.roll) || !isfinite(flat.tilt))
        return {LiveView::Raw, q.tilt, q.roll, q.roll, NAN, NAN};
    Reading ref = relative(q,flat,rig);
    return {LiveView::Waterline, q.tilt, ref.turn, ref.turn, ref.blade, ref.grip};
}

struct Result {
    Pose mean;
    float value = NAN;
    Check check = Unknown;
    int samples = 0;
};

struct Window {
    Pose first, mean;
    int n = 0;
    uint32_t start = 0, duration = 0;
    bool accepts(Pose p) const {
        return !n || (fabsf(wrap(p.sweep-first.sweep)) <= 2 &&
                      fabsf(wrap(p.roll-first.roll)) <= 1.5f && fabsf(p.tilt-first.tilt) <= .6f);
    }
    void add(Pose p, uint32_t now) {
        if (!n++) {
            first = mean = p;
            start = now;
            return;
        }
        duration = now-start;
        mean.sweep += wrap(p.sweep-mean.sweep)/n;
        mean.roll += wrap(p.roll-mean.roll)/n;
        mean.tilt += (p.tilt-mean.tilt)/n;
    }
};

struct Motion {
    float low = INFINITY, high = -INFINITY;
    int turns = 0, samples = 0, matched = 0, suspect = 0;
    bool square = false, flat = false;
    int64_t lastCatch = 0;

    void rotate(float degrees, float tilt) {
        ++samples;
        low = fminf(low, tilt);
        high = fmaxf(high, tilt);
        if (degrees < 20) {
            if (square) ++turns;
            square = false;
            flat = true;
        } else if (flat && degrees > 65) square = true;
    }

    // Compare the two most recent hull catches: an inverted stroke is
    // often not reported until the following catch. This is a warning,
    // not a correction or a claim that all unmatched strokes are reversed.
    void stroke(const oars::Probe& p, int64_t hull, int64_t prev) {
        if (p.catchUs <= lastCatch || p.finishUs <= p.catchUs || !hull) return;
        lastCatch = p.catchUs;
        ++samples;
        auto distance = [&](int64_t t) {
            double d = fabs(double(t - hull));
            return prev ? fmin(d, fabs(double(t - prev))) : d;
        };
        if (distance(p.catchUs) <= 300000) ++matched;
        else if (distance(p.catchUs) > 550000 && distance(p.finishUs) <= 250000) ++suspect;
    }
};

struct Channel {
    int axis = 2;
    uint16_t id = 0;
    uint32_t generation = 0, lastMs = 0;
    Window hold;
    Motion motion;
    Result results[Done];

    Result finish(Step step, Rig rig, bool zeroed) const {
        Result r;
        float target = 0, tolerance = 2;
        if (step < Rotate) {
            r.mean = hold.mean;
            r.samples = hold.n;
            Reading ref = relative(r.mean, results[Water].mean, rig);
            if (step == Water) {
                r.value = r.mean.tilt;
                return r;  // establishes the reference, not a validation
            } else if (step == Across) {
                if (zeroed) r.value = wrap(r.mean.sweep);
            } else if (step == Square) {
                r.value = ref.turn;
                target = 90;
                tolerance = 3;
            } else {
                r.value = ref.blade;
                target = step == Ten ? 10 : 20;
            }
        } else if (step == Rotate) {
            r.samples = motion.samples;
            r.value = motion.high - motion.low;
            tolerance = 1;
        } else {
            r.samples = motion.samples;
            r.value = motion.suspect;
            if (motion.suspect) r.check = Review;
            else if (motion.matched >= 20) r.check = Pass;
            return r;
        }
        if (isfinite(r.value)) r.check = fabsf(r.value-target) <= tolerance ? Pass : Review;
        return r;
    }
};

struct Test {
    Rig rig;
    Channel channel[2];
    unsigned mask = 0;
    Step step = Water;
    State state = Ready;
    uint32_t started = 0;
    int attempt = 0, hullCount = 0;
    int64_t hull = 0, prevHull = 0, startUs = 0;
    bool interrupted = false;

    bool uses(int k) const { return mask & (1u << k); }
    bool active() const { return state == Countdown || state == Measuring; }
    bool available(const oars::Probe p[]) const {
        if (!mask || step == Done) return false;
        for (int k = 0; k < 2; ++k) if (uses(k)) {
            const Channel& c = channel[k];
            if (c.id != p[k].id || c.generation != p[k].generation ||
                !isfinite(pose(p[k], c.axis).tilt) ||
                (step == Rotate && !isfinite(c.results[Water].mean.roll))) return false;
        }
        return true;
    }
    void start(uint32_t now) {
        ++attempt;
        started = now;
        state = Countdown;
        interrupted = false;
        hullCount = 0;
        hull = prevHull = 0;
        for (auto& c : channel) {
            c.hold = {};
            c.motion = {};
            c.results[step] = {};
        }
    }
    void advance(bool skip) {
        if (step == Done) return;
        if (skip) for (auto& c : channel) c.results[step] = {{}, NAN, Skipped, 0};
        step = Step(step + 1);
        state = Ready;
        attempt = 0;
        interrupted = false;
    }

    // Return true exactly once per completed capture. Both selected oars
    // must be stable together. Repeated UI frames are not IMU samples.
    bool tick(uint32_t now, int64_t nowUs, const oars::Probe p[], int64_t catchUs) {
        if (!active()) return false;
        if (!available(p)) {
            for (auto& c : channel) c.hold = {};
            if (state == Measuring && step >= Rotate) {
                state = Ready;
                interrupted = true;
            }
            return false;
        }
        if (state == Countdown) {
            if (now-started < WAIT_MS) return false;
            state = Measuring;
            startUs = nowUs;
            for (int k = 0; k < 2; ++k) channel[k].lastMs = p[k].packet.ms;
        }
        if (step == Row && hullCount < 20 && catchUs >= startUs && catchUs > hull) {
            prevHull = hull;
            hull = catchUs;
            ++hullCount;
        }
        bool ready = true;
        for (int k = 0; k < 2; ++k) if (uses(k)) {
            Channel& c = channel[k];
            Pose q = pose(p[k], c.axis);
            bool changed = c.lastMs != p[k].packet.ms;
            c.lastMs = p[k].packet.ms;
            if (step < Rotate) {
                if (!(p[k].packet.flags & oarproto::DIAG_STILL) || !c.hold.accepts(q)) {
                    for (auto& side : channel) side.hold = {};
                    return false;
                }
                if (changed) c.hold.add(q, p[k].packet.ms);
                ready &= c.hold.n >= 6 && c.hold.duration >= HOLD_MS;
            } else if (step == Rotate) {
                if (changed && c.motion.turns < 10)
                    c.motion.rotate(relative(q,c.results[Water].mean,rig).turn, q.tilt);
                ready &= c.motion.turns >= 10;
            } else {
                if (p[k].catchUs >= startUs && (hullCount < 20 || p[k].catchUs < hull+550000))
                    c.motion.stroke(p[k], hull, prevHull);
                ready &= hullCount >= 20 && (c.motion.samples >= 20 || nowUs-hull > 4000000);
            }
        }
        if (!ready) return false;
        for (int k = 0; k < 2; ++k) if (uses(k))
            channel[k].results[step] = channel[k].finish(step, rig, p[k].zeroed);
        state = Captured;
        return true;
    }
};
}  // namespace oartest
