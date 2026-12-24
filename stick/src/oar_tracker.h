#pragma once

// Oar angle and the stroke's turning points, from the accelerometer and gyro of one stick.
// No Arduino or M5 types in here: tools/oar_sim.py is a line-by-line Python port that is used to check
// this against simulated rowing on a PC. Keep them in step.
//
// The stick sits anywhere on the oar, in any orientation. The oar turns about the vertical pin, so the
// angle is the gyro rate projected on "up" (found from the accelerometer, and carried along by the
// gyro while the oar feathers) and integrated. The stroke is its two turning points, found where the
// rate crosses zero: the catch is the one followed by the drive, the finish the other. The drive is the
// shorter phase, and the blade turns and squares up inside the recovery, never inside the drive. That works
// the same on stroke side and bow side and for any mounting.
//
// The catch here is the oar turning round at the stern end of the arc, not the blade entering the
// water. Everything is timed the same way on every stick, so seats can still be compared with each other.
//
// The blade: the turn of the oar about its own shaft is "up" seen round the shaft, from a fixed direction
// on the stick. Where it is square is learnt from the middle of every drive, so the mounting does not
// matter; feathered is the middle of the recovery. The tilt of the shaft is the angle between the shaft
// and level; which end is the blade is learnt from the stroke too: it is lower in the drive.
//
// Which way the drive turns and which end is the blade do not change while the stick stays on the oar. Both
// are gathered over real strokes only (wide, with a feathering blade), not from the oar being handled in a
// pause, and once known they only change when several strokes say otherwise: the stick was moved.
//
// Square to the boat can be found without the button. The oar turns about a pin on the boat, so what the
// accelerometer feels is gravity, the swing of the oar about the pin (known from the gyro once it is known
// where the stick sits) and the boat itself, which surges along its axis with every stroke. Across the
// boat there is (nearly) nothing: square is the level direction in which the rest adds up to the least.
// Where the stick sits is fitted at the same time. Once it is known it is also taken out of the
// accelerometer before that corrects "up", which otherwise drifts away in a long outing.

#include <math.h>
#include <stdint.h>

namespace oartrack {

constexpr float RATE_FILTER_HZ = 8.0f;     // low pass on the yaw rate used to find the turns
constexpr float MIN_ARC_DEG = 15.0f;       // a stroke is at least this wide
constexpr float STRONG_DPS = 20.0f;        // a phase must reach this rate before its end counts
constexpr float MIN_PHASE_S = 0.15f;       // shortest drive or recovery
constexpr float MAX_PHASE_S = 6.0f;        // longer than this is a pause
constexpr int MID_LEARN_STROKES = 4;       // strokes that set where the arc is centred after a zero
constexpr float MID_GAIN = 0.5f;           // share of the drift taken out per stroke
constexpr float MID_MAX_ERR_DEG = 35.0f;   // a bigger jump of the arc is a new position, not drift
constexpr float CENTRIPETAL_DPS = 15.0f;   // swing rate at which "up" along the shaft is trusted half
constexpr float TANGENTIAL_DPS2 = 50.0f;   // swing acceleration at which "up" across the shaft is trusted half
constexpr int SHAPE_N = 1200;              // 12 s of samples at 100 Hz: the longest recovery and drive
constexpr float FEATHER_MIN_DEG = 30.0f;   // a smaller turn of the blade is not feathering
constexpr float TURN_SEARCH_S = 0.3f;      // the blade may turn this far past the catch or before the finish
constexpr float TILT_SIDE_DEG = 1.0f;      // drive and recovery tilt must differ this much to tell the blade end
constexpr float REAL_ARC_DEG = 45.0f;      // only strokes this wide, with the blade turning this far, tell
constexpr float REAL_FEATHER_DEG = 45.0f;  // how the stick is mounted
constexpr float DIR_VOTE_MAX = 0.7f;       // most that one sign can say about which phase is the drive
constexpr float DIR_HINT = 0.2f;           // evidence that beats the length of the phases alone
constexpr float DIR_LOCK = 1.5f;           // evidence that settles which way the drive turns
constexpr float DIR_MAX = 4.0f;            // no more is kept, so a moved stick is noticed in a few strokes
constexpr float END_VOTE_MAX = 8.0f;       // the same for the blade end, in degrees of tilt
constexpr float END_LOCK = 12.0f;
constexpr float END_MAX = 24.0f;
constexpr float SQUARE_GAIN = 0.3f;        // share of a new square taken per stroke once that is settled
constexpr float AUTO_TAU_S = 40.0f;        // the boat's surge is summed over about this long
constexpr int AUTO_MIN_STROKES = 12;       // strokes summed before square is looked for
constexpr int AUTO_STEADY = 4;             // square must come out the same this many strokes running
constexpr float AUTO_STEADY_DEG = 2.0f;    // within this
constexpr float AUTO_MAX_RHO_M = 2.5f;     // a stick further than this from the pin is a bad fit
constexpr float AUTO_RHO_STEADY_M = 0.05f; // where the stick sits must hold this well from stroke to stroke
constexpr float AUTO_GAIN = 0.3f;          // share of a new square taken per stroke once zeroed
constexpr float G = 9.81f;

struct Stroke {
    uint8_t no = 0;
    double catchT = 0, finishT = 0;  // seconds on the caller's clock
    float catchDeg = 0, finishDeg = 0;
    float recoveryS = 0;  // previous finish to this catch, 0 = unknown
    // The blade, over the recovery before this catch and over this drive. NAN when unknown.
    float featherDeg = NAN;       // how far the blade turned from square in the recovery
    float featherS = NAN;         // it was half way flat this long after the previous finish
    float squareS = NAN;          // it was half way square again this long before the catch (negative: after)
    float driveTiltDeg = NAN;     // the shaft's tilt in the middle of the drive, positive with the blade end up
    float recoveryTiltDeg = NAN;  // the same in the middle of the recovery
};

class Tracker {
public:
    // One IMU sample: time in seconds, acceleration in g, rotation rate in degrees per second.
    void update(double t, const float a[3], const float w[3]) {
        if (!started_) {
            started_ = true;
            t0_ = prevT_ = t;
            float m = norm(a);
            if (m < 0.5f) return;
            for (int i = 0; i < 3; i++) u_[i] = a[i] / m;
            haveU_ = true;
            return;
        }
        double tPrev = prevT_;
        double dtd = t - tPrev;
        prevT_ = t;
        if (!haveU_) {
            float m = norm(a);
            if (m < 0.5f) return;
            for (int i = 0; i < 3; i++) u_[i] = a[i] / m;
            haveU_ = true;
            return;
        }
        if (dtd <= 0) return;
        float dt = dtd > 0.1 ? 0.1f : (float)dtd;

        float m = norm(a);
        // The IMU samples the rate at an instant; the step since the last sample turned at about the mean.
        float wnow[3] = {w[0] - bias_[0], w[1] - bias_[1], w[2] - bias_[2]};
        float pw[3];
        for (int i = 0; i < 3; i++) pw[i] = havePrevW_ ? prevW_[i] : wnow[i];
        float wc[3] = {0.5f * (wnow[0] + pw[0]), 0.5f * (wnow[1] + pw[1]), 0.5f * (wnow[2] + pw[2])};
        for (int i = 0; i < 3; i++) prevW_[i] = wnow[i];
        havePrevW_ = true;
        bool quiet = norm(wc) < 3.0f && fabsf(m - 1.0f) < 0.05f;
        stillS_ = quiet ? stillS_ + dt : 0;
        still_ = stillS_ > 0.5f;
        if (still_) {
            // Gyro bias: quick at the start (the stick is usually put down to switch on), slow after.
            float k = dt / ((t - t0_) < 10.0 ? 0.5f : 5.0f);
            for (int i = 0; i < 3; i++) bias_[i] += (w[i] - bias_[i]) * k;
        }

        // "Up" in the stick's own frame: carried along by the gyro, pulled towards the accelerometer
        // when that reads about 1 g (the oar is hardly accelerating).
        // Turned by the exact rotation (Rodrigues), not a small step: the blade feathers at several
        // hundred degrees a second and a plain step would tilt "up" by a few degrees each time.
        const float D2R = 0.017453292f;
        float wn = norm(wc);
        if (wn > 1e-3f) {
            float phi = wn * D2R * dt;
            float n[3] = {wc[0] / wn, wc[1] / wn, wc[2] / wn};
            float cp = cosf(phi), sp = sinf(phi);
            float nu = n[0] * u_[0] + n[1] * u_[1] + n[2] * u_[2];
            float cr[3] = {n[1] * u_[2] - n[2] * u_[1], n[2] * u_[0] - n[0] * u_[2], n[0] * u_[1] - n[1] * u_[0]};
            for (int i = 0; i < 3; i++) u_[i] = u_[i] * cp - cr[i] * sp + n[i] * nu * (1.0f - cp);
        }
        bool lever = rhoKnown_ && !quiet;
        float g[3] = {a[0], a[1], a[2]};
        if (lever) {
            // Where the stick sits on the oar is known: take the oar's own swing out of the accelerometer.
            // What is left is gravity and the boat, whose surge comes and goes within every stroke.
            float wr[3], al[3], c1[3], wxr[3], c2[3];
            for (int i = 0; i < 3; i++) {
                wr[i] = wnow[i] * D2R;
                al[i] = (wnow[i] - pw[i]) * D2R / dt;
            }
            cross(al, rho_, c1);
            cross(wr, rho_, wxr);
            cross(wr, wxr, c2);
            for (int i = 0; i < 3; i++) g[i] = a[i] - (c1[i] + c2[i]) / G;
            m = norm(g);
        }
        if (fabsf(m - 1.0f) < 0.1f) {
            float k = dt / (quiet ? 0.3f : 3.0f);
            float du[3] = {k * (g[0] / m - u_[0]), k * (g[1] / m - u_[1]), k * (g[2] / m - u_[2])};
            if (shaftValid_ && !quiet && !lever) {
                // The swing pushes the stick along the shaft (centripetal, gone where the oar turns round)
                // and across it (tangential, gone where the swing is steady). Each part of "up" is only
                // pulled towards the accelerometer while its push is small; the blade dropping at the catch
                // turns the oar about a level axis, and an "up" that is off would leak that into the swing.
                float h[3] = {u_[1] * shaft_[2] - u_[2] * shaft_[1], u_[2] * shaft_[0] - u_[0] * shaft_[2],
                              u_[0] * shaft_[1] - u_[1] * shaft_[0]};
                float hn = norm(h);
                if (hn > 0.3f) {
                    for (int i = 0; i < 3; i++) h[i] /= hn;
                    float ws = wf_ / CENTRIPETAL_DPS, wa = wfRate_ / TANGENTIAL_DPS2;
                    ws *= ws;
                    wa *= wa;
                    float gs = 1.0f / (1.0f + ws * ws), gh = 1.0f / (1.0f + wa * wa);
                    float ds = dot(du, shaft_), dh = dot(du, h);
                    for (int i = 0; i < 3; i++) du[i] += (gs - 1.0f) * ds * shaft_[i] + (gh - 1.0f) * dh * h[i];
                }
            }
            for (int i = 0; i < 3; i++) u_[i] += du[i];
        }
        float un = norm(u_);
        for (int i = 0; i < 3; i++) u_[i] /= un;

        learnShaft(wc, wn, dt);
        float yaw = wc[0] * u_[0] + wc[1] * u_[1] + wc[2] * u_[2];  // degrees per second about up
        float su = shaft_[0] * u_[0] + shaft_[1] * u_[1] + shaft_[2] * u_[2];
        if (shaftValid_ && fabsf(su) < 0.35f) {  // a shaft pointing up is not a shaft
            // Feathering turns the oar about its own axis, a few hundred degrees a second, twice a stroke
            // and right at the catch and the finish. A little error in "up" lets that leak into the yaw
            // rate and shifts the turning points. What matters is how fast the shaft's direction swings
            // round the vertical, which leaves the rotation about the shaft itself out:
            // (w.up - (s.up)(w.s)) / (1 - (s.up)^2). A tilt error in "up" along the shaft drops out too.
            float ws = wc[0] * shaft_[0] + wc[1] * shaft_[1] + wc[2] * shaft_[2];
            float den = 1.0f - su * su;
            if (den < 0.5f) den = 0.5f;
            yaw = (yaw - su * ws) / den;
        }
        theta_ += yaw * dt;
        noteShape(t, su);
        noteBoat(t, a, wnow, su, dt);
        float alpha = 1.0f - expf(-6.2831853f * RATE_FILTER_HZ * dt);
        float prevWf = wf_;
        wf_ += (yaw - wf_) * alpha;
        wfRate_ = (wf_ - prevWf) / dt;
        detect(t, tPrev, prevWf);
    }

    // The oar is square to the boat right now: this is zero degrees.
    void zero() {
        zeroOff_ = theta_;
        zeroed_ = true;
        midRefValid_ = false;
        midN_ = 0;
        midSum_ = 0;
    }

    // Degrees, positive towards the stern once the catch has been told from the finish.
    float angleDeg() const { return sgn_ * (theta_ - zeroOff_); }
    bool zeroed() const { return zeroed_ || autoZeroed_; }
    // Zeroed by the stick itself, not (yet) by hand; a zero by hand wins.
    bool autoZeroed() const { return autoZeroed_ && !zeroed_; }
    bool still() const { return still_; }
    uint32_t strokeCount() const { return strokes_; }
    const Stroke& last() const { return last_; }
    // Strokes per minute from the last two catches, 0 when unknown or stale.
    float rateSpm(double now) const { return rate_ > 0 && now - last_.catchT < 8.0 ? rate_ : 0; }
    float arcDeg() const { return arcEma_; }
    // The blade's turn now: 0 square, about 90 feathered. NAN until a stroke has shown both.
    float featherNowDeg() const {
        if (!squareValid_ || isnan(rollNow_)) return NAN;
        return featherSgn_ * wrap180(rollNow_ - squareRoll_);
    }
    // The shaft's tilt now, positive with the blade end up. NAN until the blade end is known.
    float tiltNowDeg() const { return tiltKnown_ && !isnan(elNow_) ? tiltSgn_ * elNow_ : NAN; }

    // Read-only diagnostics, including before the first full stroke.
    const float* upVector() const { return haveU_ ? u_ : nullptr; }
    const float* shaftVector() const { return shaftValid_ ? shaft_ : nullptr; }
    int phaseDirection() const {
        if (!catchKind_ || fabsf(wf_) < 5) return 0;
        return wf_ * catchKind_ < 0 ? 1 : -1;  // drive / recovery
    }

private:
    static float norm(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
    static float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    static float wrap180(float d) { return d - 360.0f * floorf((d + 180.0f) / 360.0f); }
    static void cross(const float* a, const float* b, float* out) {
        out[0] = a[1] * b[2] - a[2] * b[1];
        out[1] = a[2] * b[0] - a[0] * b[2];
        out[2] = a[0] * b[1] - a[1] * b[0];
    }
    static float det3(const float m[3][3]) {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    }
    // x with a x = b, by Cramer's rule. False when a is (nearly) singular.
    static bool solve3(const float a[3][3], const float b[3], float x[3]) {
        float d = det3(a);
        float scale = fabsf(a[0][0] * a[1][1] * a[2][2]);
        if (scale <= 0 || fabsf(d) < 1e-6f * scale) return false;
        for (int c = 0; c < 3; c++) {
            float m[3][3];
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 3; k++) m[r][k] = k == c ? b[r] : a[r][k];
            x[c] = det3(m) / d;
        }
        return true;
    }

    // One sample of the boat for the auto zero. Square to the boat is a level direction n = c e1 + s e2,
    // e1 and e2 being level axes that stay put while the oar swings (theta turns the shaft back to them).
    // Across the boat the stick feels only the oar's swing about the pin, the stick sitting at rho:
    // n.(f - K rho) = 0, K = [alpha]x + [w]x[w]x. That is linear in (c, s, c rho, s rho), so a running sum
    // of v v' (8 x 8) is all that is kept.
    void noteBoat(double t, const float a[3], const float wd[3], float su, float dt) {
        const float D2R = 0.017453292f;
        float w[3] = {wd[0] * D2R, wd[1] * D2R, wd[2] * D2R};
        bool have = azHavePrev_;
        float pw[3], pf[3];
        for (int i = 0; i < 3; i++) {
            pw[i] = azPw_[i];
            pf[i] = azPf_[i];
            azPw_[i] = w[i];
            azPf_[i] = a[i];
        }
        azHavePrev_ = true;
        bool rowing = haveCatch_ && t - prevCatchT_ < MAX_PHASE_S;
        if (!have || !rowing || !shaftValid_ || fabsf(su) >= 0.35f) return;
        float sh[3] = {shaft_[0] - su * u_[0], shaft_[1] - su * u_[1], shaft_[2] - su * u_[2]};
        float n = norm(sh);
        for (int i = 0; i < 3; i++) sh[i] /= n;
        float tt[3];
        cross(u_, sh, tt);
        float c = cosf(theta_ * D2R), s = sinf(theta_ * D2R);
        float e[2][3];
        for (int i = 0; i < 3; i++) {
            e[0][i] = c * sh[i] - s * tt[i];
            e[1][i] = s * sh[i] + c * tt[i];
        }
        float wm[3], al[3], fm[3];
        for (int i = 0; i < 3; i++) {
            wm[i] = 0.5f * (w[i] + pw[i]);
            al[i] = (w[i] - pw[i]) / dt;
            fm[i] = 0.5f * G * (a[i] + pf[i]);
        }
        float ww = dot(wm, wm);
        float v[8] = {dot(fm, e[0]), dot(fm, e[1])};
        for (int j = 0; j < 2; j++) {
            float q[3];
            cross(e[j], al, q);
            float we = dot(wm, e[j]);
            for (int i = 0; i < 3; i++) v[2 + 3 * j + i] = -(q[i] + wm[i] * we - e[j][i] * ww);
        }
        float k = dt / AUTO_TAU_S;
        for (int i = 0; i < 8; i++)
            for (int j = i; j < 8; j++) azM_[i][j] += k * (v[i] * v[j] - azM_[i][j]);
        azFed_ = true;
    }

    // Square to the boat in degrees of theta (modulo 180), and where the stick sits (m from the pin, in the
    // stick's frame). For every direction the stick's place is a least squares fit; square is the direction
    // that leaves the least. False when the sums do not tell.
    bool solveBoat(float& best, float rho[3]) const {
        const float D2R = 0.017453292f;
        static const int ri[4][2] = {{0, 1}, {2, 5}, {3, 6}, {4, 7}};
        float res[180];
        int kmin = 0;
        for (int k = 0; k < 180; k++) {
            float rc[2] = {cosf(k * D2R), sinf(k * D2R)};
            float nm[4][4];
            for (int p = 0; p < 4; p++)
                for (int q = p; q < 4; q++) {
                    float acc = 0;
                    for (int x = 0; x < 2; x++)
                        for (int y = 0; y < 2; y++) {
                            int i = ri[p][x], j = ri[q][y];
                            acc += rc[x] * rc[y] * (i <= j ? azM_[i][j] : azM_[j][i]);
                        }
                    nm[p][q] = nm[q][p] = acc;
                }
            float am[3][3], b[3] = {nm[1][0], nm[2][0], nm[3][0]}, x[3];
            for (int r = 0; r < 3; r++)
                for (int c = 0; c < 3; c++) am[r][c] = nm[r + 1][c + 1];
            if (!solve3(am, b, x)) return false;
            res[k] = nm[0][0] - dot(b, x);
            if (k == 0 || res[k] < res[kmin]) {
                kmin = k;
                for (int i = 0; i < 3; i++) rho[i] = -x[i];
            }
        }
        float r0 = res[(kmin + 179) % 180], r1 = res[kmin], r2 = res[(kmin + 1) % 180];
        float den = r0 - 2 * r1 + r2;
        float off = den > 0 ? 0.5f * (r0 - r2) / den : 0.0f;
        best = fmodf(kmin + off + 180.0f, 180.0f);
        return true;
    }

    // After every stroke: once square comes out the same a few strokes running, it is zero, unless the
    // stick was zeroed by hand. From then on it follows slowly. Where the stick sits is used as soon as
    // that holds, for "up".
    void autoZero(float cth, float fth) {
        // Surge identifies an axis, not its direction. After handling the oar the
        // nearest solution to the old zero can be a half turn out indefinitely.
        // Only switch branches after several full sweeps agree. Preserve the
        // measured square within that branch, even if the solver is now noisy.
        float mid = 0.5f * (cth + fth);
        if (autoZeroed_ && !zeroed_) {
            float arc = fabsf(cth - fth);
            float delta = mid - zeroOff_;
            int turns = (int)roundf(delta / 180.0f);
            if (arc < 45 || arc > 130 || fabsf(delta - turns * 180.0f) > 40) turns = 0;
            if (turns != azTurns_) azTurnsN_ = 0;
            azTurns_ = turns;
            if (turns && ++azTurnsN_ >= AUTO_STEADY) {
                zeroOff_ += turns * 180.0f;
                azTurnsN_ = 0;
            }
        }
        if (azFed_) azStrokes_++;
        if (azStrokes_ < AUTO_MIN_STROKES) return;
        float best, rho[3];
        if (!solveBoat(best, rho) || norm(rho) > AUTO_MAX_RHO_M) {
            azN_ = 0;
            rhoN_ = 0;
            return;
        }
        float d[3] = {rho[0] - rhoPrev_[0], rho[1] - rhoPrev_[1], rho[2] - rhoPrev_[2]};
        rhoN_ = norm(d) < AUTO_RHO_STEADY_M ? rhoN_ + 1 : 0;
        for (int i = 0; i < 3; i++) rhoPrev_[i] = rho[i];
        if (rhoN_ >= AUTO_STEADY) {
            for (int i = 0; i < 3; i++) rho_[i] = rho[i];
            rhoKnown_ = true;
        }

        azHist_[azHead_] = best;
        azHead_ = (azHead_ + 1) % AUTO_STEADY;
        if (azN_ < AUTO_STEADY) {
            azN_++;
            return;
        }
        for (int i = 0; i < AUTO_STEADY; i++)
            if (fabsf(wrap180(2.0f * (azHist_[i] - best)) * 0.5f) > AUTO_STEADY_DEG) return;
        if (zeroed_) return;
        float ref = autoZeroed_ ? zeroOff_ : mid;
        float z = best + 180.0f * roundf((ref - best) / 180.0f);
        if (autoZeroed_) {
            zeroOff_ += AUTO_GAIN * (z - zeroOff_);
        } else {
            zeroOff_ = z;
            autoZeroed_ = true;
        }
    }

    // The blade's turn and the shaft's tilt for this sample, kept for the next stroke.
    void noteShape(double t, float su) {
        const float R2D = 57.29578f;
        elNow_ = rollNow_ = NAN;
        if (shaftValid_) {
            // The turn is measured from a stick axis well off the shaft; a new one starts a new zero.
            if (fabsf(shaft_[refAxis_]) > 0.8f) {
                int k = 0;
                for (int i = 1; i < 3; i++)
                    if (fabsf(shaft_[i]) < fabsf(shaft_[k])) k = i;
                refAxis_ = k;
                squareValid_ = false;
            }
            float es = shaft_[refAxis_];
            float r[3] = {-es * shaft_[0], -es * shaft_[1], -es * shaft_[2]};
            r[refAxis_] += 1.0f;
            float rn = norm(r);
            for (int i = 0; i < 3; i++) r[i] /= rn;
            float q[3] = {shaft_[1] * r[2] - shaft_[2] * r[1], shaft_[2] * r[0] - shaft_[0] * r[2],
                          shaft_[0] * r[1] - shaft_[1] * r[0]};
            rollNow_ = atan2f(dot(u_, q), dot(u_, r)) * R2D;
            elNow_ = asinf(su > 1.0f ? 1.0f : (su < -1.0f ? -1.0f : su)) * R2D;
        }
        shapeT_[shapeHead_] = t;
        shapeEl_[shapeHead_] = elNow_;
        shapeRoll_[shapeHead_] = rollNow_;
        shapeHead_ = (shapeHead_ + 1) % SHAPE_N;
        if (shapeCount_ < SHAPE_N) shapeCount_++;
    }

    // Index of the k-th oldest sample kept.
    int shapeAt(int k) const { return (shapeHead_ - shapeCount_ + k + SHAPE_N) % SHAPE_N; }

    // When the blade's turn from square (signed so feathered is positive) crosses half of `full` between
    // a and b: the first time it goes up, or the last time it comes down. NAN when it does not.
    float crossing(double a, double b, float square, float sgn, float full, bool up) const {
        const float half = 0.5f * full;
        float found = NAN;
        bool havePrev = false;
        double pt = 0;
        float pd = 0;
        for (int k = 0; k < shapeCount_; k++) {
            int i = shapeAt(k);
            double t = shapeT_[i];
            if (t < a || t > b || isnan(shapeRoll_[i])) {
                havePrev = false;
                continue;
            }
            float d = sgn * wrap180(shapeRoll_[i] - square);
            if (havePrev) {
                bool cross = up ? (pd < half && d >= half) : (pd >= half && d < half);
                if (cross) {
                    float f = (half - pd) / (d - pd);
                    found = (float)(pt + (t - pt) * f);
                    if (up) return found;
                }
            }
            havePrev = true;
            pt = t;
            pd = d;
        }
        return found;
    }

    // The blade over the recovery before this catch (when known) and over this drive.
    void measureBlade(Stroke& s, double ct, double ft) {
        const float D2R = 0.017453292f, R2D = 57.29578f;
        double d = ft - ct;
        double a = ct + 0.25 * d, b = ft - 0.25 * d;
        float elSum = 0, cs = 0, sn = 0;
        int n = 0;
        for (int k = 0; k < shapeCount_; k++) {
            int i = shapeAt(k);
            if (shapeT_[i] < a || shapeT_[i] > b || isnan(shapeRoll_[i])) continue;
            elSum += shapeEl_[i];
            cs += cosf(shapeRoll_[i] * D2R);
            sn += sinf(shapeRoll_[i] * D2R);
            n++;
        }
        if (n < 5) return;
        float square = atan2f(sn, cs) * R2D;
        float driveEl = elSum / n;
        if (s.recoveryS <= 0) return;

        double pf = ct - s.recoveryS;
        double ra = pf + s.recoveryS / 3.0, rb = ct - s.recoveryS / 3.0;
        float recEl = 0, rcs = 0, rsn = 0;
        int mn = 0;
        for (int k = 0; k < shapeCount_; k++) {
            int i = shapeAt(k);
            double t = shapeT_[i];
            if (t < ra || t > rb || isnan(shapeRoll_[i])) continue;
            recEl += shapeEl_[i];
            rcs += cosf(shapeRoll_[i] * D2R);
            rsn += sinf(shapeRoll_[i] * D2R);
            mn++;
        }
        if (mn < 3) return;
        recEl /= mn;

        if (tiltKnown_) {
            s.driveTiltDeg = tiltSgn_ * driveEl;
            s.recoveryTiltDeg = tiltSgn_ * recEl;
        }

        float turn = wrap180(atan2f(rsn, rcs) * R2D - square);
        float full = fabsf(turn);
        float sgn = turn >= 0 ? 1.0f : -1.0f;
        s.featherDeg = full;
        if (full < FEATHER_MIN_DEG) return;
        // One odd stroke does not move square far.
        if (squareValid_ && dirLocked_) squareRoll_ += SQUARE_GAIN * wrap180(square - squareRoll_);
        else squareRoll_ = square;
        featherSgn_ = sgn;
        squareValid_ = true;
        float tf = crossing(pf - TURN_SEARCH_S, ct, square, sgn, full, true);
        float ts = crossing(pf, ct + TURN_SEARCH_S, square, sgn, full, false);
        if (!isnan(tf)) s.featherS = (float)(tf - pf);
        if (!isnan(ts)) s.squareS = (float)(ct - ts);
    }

    // The shaft is the axis the gyro turns about hardest: the feathering is several times faster than
    // the swing of the oar. It is the dominant direction of the rotation-rate covariance, found with a
    // power iteration a sample at a time. Only trusted when that direction really dominates.
    void learnShaft(const float wc[3], float wn, float dt) {
        if (wn > 5.0f) {
            const float k = dt / 20.0f;  // the last twenty seconds of movement
            const float keep = 1.0f - k;
            const float kw = k * wn * wn * 1e-4f;  // weighted by the rate squared: the feathering stands out even more
            cov_[0] = keep * cov_[0] + kw * wc[0] * wc[0];
            cov_[1] = keep * cov_[1] + kw * wc[0] * wc[1];
            cov_[2] = keep * cov_[2] + kw * wc[0] * wc[2];
            cov_[3] = keep * cov_[3] + kw * wc[1] * wc[1];
            cov_[4] = keep * cov_[4] + kw * wc[1] * wc[2];
            cov_[5] = keep * cov_[5] + kw * wc[2] * wc[2];
        }
        float v[3] = {cov_[0] * shaft_[0] + cov_[1] * shaft_[1] + cov_[2] * shaft_[2],
                      cov_[1] * shaft_[0] + cov_[3] * shaft_[1] + cov_[4] * shaft_[2],
                      cov_[2] * shaft_[0] + cov_[4] * shaft_[1] + cov_[5] * shaft_[2]};
        float vn = norm(v);
        if (vn < 1e-3f) return;
        for (int i = 0; i < 3; i++) shaft_[i] = v[i] / vn;
        // The axis has no direction of its own. After other movements it must not come back end for end.
        if (endLocked_ && dot(shaft_, bladeAxis_) < 0)
            for (int i = 0; i < 3; i++) shaft_[i] = -shaft_[i];
        float trace = cov_[0] + cov_[3] + cov_[5];
        float lam = shaft_[0] * v[0] + shaft_[1] * v[1] + shaft_[2] * v[2];
        shaftValid_ = trace > 2000.0f && lam > 0.65f * trace;
    }

    void detect(double t, double prevT, float prevWf) {
        float h = 0.15f * arcEma_;
        h = h < 6.0f ? 6.0f : (h > 15.0f ? 15.0f : h);

        if (dir_ == 0) {
            if (!seeded_) {
                seeded_ = true;
                lo_ = hi_ = theta_;
            }
            if (theta_ > hi_) hi_ = theta_;
            if (theta_ < lo_) lo_ = theta_;
            if (theta_ > lo_ + 2 * h) startDir(+1);
            else if (theta_ < hi_ - 2 * h) startDir(-1);
            return;
        }

        float s = (float)dir_;
        // Moving on in the current direction: the running extreme of the angle.
        if (s * (theta_ - extreme_) >= 0) {
            extreme_ = theta_;
            extremeT_ = t;
        }
        if (s * wf_ >= STRONG_DPS) {
            strongSeen_ = true;
            crossT_ = -1;
        } else if (strongSeen_ && crossT_ < 0 && s * wf_ <= 0) {
            float d = prevWf - wf_;
            double f = d != 0 ? prevWf / d : 1.0;
            crossT_ = prevT + (t - prevT) * f;
        }
        // The reversal is confirmed once the angle has come back by h.
        if (s * (extreme_ - theta_) >= h) {
            // The rate was low passed: take its delay off. Never earlier than the previous turn.
            double turnT = crossT_ >= 0 ? crossT_ - 1.0 / (6.2831853 * RATE_FILTER_HZ) : extremeT_;
            if (haveLast_ && turnT < lastT_) turnT = extremeT_;
            confirm(dir_, extreme_, turnT);
            dir_ = -dir_;
            extreme_ = theta_;
            extremeT_ = t;
            strongSeen_ = false;
            crossT_ = -1;
        }
    }

    void startDir(int d) {
        dir_ = d;
        extreme_ = theta_;
        extremeT_ = prevT_;
        strongSeen_ = false;
        crossT_ = -1;
    }

    void confirm(int kind, float th, double tt) {
        float pending = 0;
        if (haveLast_ && lastKind_ == -kind) {
            if (fabsf(th - lastTh_) < MIN_ARC_DEG) return;  // a bump, not a turn
            double seg = tt - lastT_;
            if (seg < MIN_PHASE_S || seg > MAX_PHASE_S) {
                haveLast_ = false;
            } else {
                int idx = lastKind_ > 0 ? 0 : 1;
                segAfter_[idx] = segN_[idx] ? 0.7f * segAfter_[idx] + 0.3f * (float)seg : (float)seg;
                if (segN_[idx] < 100) segN_[idx]++;
                float arc = fabsf(th - lastTh_);
                arcEma_ = arcN_ ? 0.7f * arcEma_ + 0.3f * arc : arc;
                arcN_++;
                learnMounting(lastT_, tt, arc);
                if (catchKind_ != 0 && kind != catchKind_) pending = emit(lastT_, lastTh_, tt, th);
            }
        }
        lastKind_ = kind;
        lastT_ = tt;
        lastTh_ = th;
        haveLast_ = true;
        if (pending != 0) {
            theta_ += pending;
            lastTh_ += pending;
        }
    }

    // One phase of the stroke, from turn to turn.
    struct Phase {
        int kind = 0;  // the turn it started with: +1 peak, -1 trough
        double a = 0, b = 0;
        float arc = 0;
        bool shape = false;       // the two below are known
        float el = 0, roll = 0;   // the shaft's elevation and the blade's turn in the middle half
    };

    void phaseShape(Phase& p) const {
        const float D2R = 0.017453292f, R2D = 57.29578f;
        double d = p.b - p.a;
        double a = p.a + 0.25 * d, b = p.b - 0.25 * d;
        float el = 0, cs = 0, sn = 0;
        int n = 0;
        for (int k = 0; k < shapeCount_; k++) {
            int i = shapeAt(k);
            if (shapeT_[i] < a || shapeT_[i] > b || isnan(shapeRoll_[i])) continue;
            el += shapeEl_[i];
            cs += cosf(shapeRoll_[i] * D2R);
            sn += sinf(shapeRoll_[i] * D2R);
            n++;
        }
        p.shape = n >= 5;
        if (!p.shape) return;
        p.el = el / n;
        p.roll = atan2f(sn, cs) * R2D;
    }

    // The part of a phase in which the blade is turned as in the middle of the other phase.
    float turnedShare(const Phase& p, float other) const {
        int n = 0, m = 0;
        for (int k = 0; k < shapeCount_; k++) {
            int i = shapeAt(k);
            if (shapeT_[i] < p.a || shapeT_[i] > p.b || isnan(shapeRoll_[i])) continue;
            n++;
            if (fabsf(wrap180(shapeRoll_[i] - other)) < fabsf(wrap180(shapeRoll_[i] - p.roll))) m++;
        }
        return n ? (float)m / n : 0.0f;
    }

    static float limit(float x, float m) { return x < -m ? -m : (x > m ? m : x); }

    // A phase has ended: which turn is the catch, and which end of the shaft is the blade.
    void learnMounting(double a, double b, float arc) {
        Phase now;
        now.kind = lastKind_;
        now.a = a;
        now.b = b;
        now.arc = arc;
        phaseShape(now);
        Phase p = phase_;
        phase_ = now;
        // Until real strokes have been seen the length of the phases has to do.
        if (!dirLocked_ && fabsf(dirEv_) <= DIR_HINT) classify();
        if (p.kind != -now.kind || fabs(p.b - a) > 0.01 || !p.shape || !now.shape) return;
        if (p.arc < REAL_ARC_DEG || arc < REAL_ARC_DEG || fabsf(wrap180(p.roll - now.roll)) < REAL_FEATHER_DEG) return;

        // Two signs that this phase is the drive (+) or the one before it: it is the shorter one, and the
        // blade turned and squared up inside the other.
        float r = limit(logf((float)((p.b - p.a) / (b - a))), DIR_VOTE_MAX);
        if (fabsf(r) <= 0.1f) r = 0;
        float c = limit(5.0f * (turnedShare(p, now.roll) - turnedShare(now, p.roll)), DIR_VOTE_MAX);
        dirEv_ = limit(dirEv_ + (r + c) * now.kind, DIR_MAX);
        if (fabsf(dirEv_) >= DIR_LOCK) dirLocked_ = true;
        int was = catchKind_;
        if (fabsf(dirEv_) >= (dirLocked_ ? DIR_LOCK : DIR_HINT)) catchKind_ = dirEv_ > 0 ? +1 : -1;
        if (catchKind_ == 0) return;
        if (was != 0 && was != catchKind_) {
            // What was gathered so far had the drive and the recovery the wrong way round.
            endEv_ = -endEv_;
            squareValid_ = false;
        }

        // The blade end is lower in the drive than in the recovery.
        const Phase& drive = now.kind == catchKind_ ? now : p;
        const Phase& rec = now.kind == catchKind_ ? p : now;
        float lift = limit(rec.el - drive.el, END_VOTE_MAX);
        if (fabsf(lift) < TILT_SIDE_DEG) return;
        endEv_ = limit(endEv_ + lift, END_MAX);
        if (fabsf(endEv_) >= END_LOCK) endLocked_ = true;
        if (fabsf(endEv_) >= (endLocked_ ? END_LOCK : TILT_SIDE_DEG)) {
            tiltSgn_ = endEv_ > 0 ? 1.0f : -1.0f;
            tiltKnown_ = true;
        }
        if (endLocked_)
            for (int i = 0; i < 3; i++) bladeAxis_[i] = shaft_[i];
    }

    // The turn followed by the shorter phase is the catch. Switches only on a clear difference.
    void classify() {
        if (!segN_[0] || !segN_[1]) return;
        if (segAfter_[0] < 0.9f * segAfter_[1]) catchKind_ = +1;
        else if (segAfter_[1] < 0.9f * segAfter_[0]) catchKind_ = -1;
    }

    // Records a stroke; returns the shift to apply to the angle to take out gyro drift.
    float emit(double ct, float cth, double ft, float fth) {
        if (ft - ct < MIN_PHASE_S) return 0;
        sgn_ = cth >= fth ? 1.0f : -1.0f;
        autoZero(cth, fth);  // publish endpoints and live angle against the same zero
        Stroke s;
        s.no = (uint8_t)(strokes_ + 1);
        s.catchT = ct;
        s.finishT = ft;
        s.catchDeg = sgn_ * (cth - zeroOff_);
        s.finishDeg = sgn_ * (fth - zeroOff_);
        s.recoveryS = 0;
        if (haveFinish_ && ct - prevFinishT_ >= 0.2 && ct - prevFinishT_ <= MAX_PHASE_S)
            s.recoveryS = (float)(ct - prevFinishT_);
        measureBlade(s, ct, ft);
        if (haveCatch_ && ct - prevCatchT_ > 0.8 && ct - prevCatchT_ < MAX_PHASE_S * 1.5)
            rate_ = (float)(60.0 / (ct - prevCatchT_));
        else
            rate_ = 0;
        prevCatchT_ = ct;
        haveCatch_ = true;
        prevFinishT_ = ft;
        haveFinish_ = true;
        strokes_++;
        last_ = s;

        // Where the arc is centred drifts with the gyro bias. After a zero the first strokes set where it
        // belongs, and from then on it is pulled back there, a part of the error per stroke.
        float mid = 0.5f * (cth + fth);
        if (!midRefValid_) {
            midSum_ += mid;
            if (++midN_ >= MID_LEARN_STROKES) {
                midRef_ = midSum_ / midN_;
                midRefValid_ = true;
            }
            return 0;
        }
        float err = mid - midRef_;
        if (fabsf(err) > MID_MAX_ERR_DEG) {
            midRefValid_ = false;
            midN_ = 0;
            midSum_ = 0;
            return 0;
        }
        return -MID_GAIN * err;
    }

    bool started_ = false, haveU_ = false, still_ = false, zeroed_ = false;
    double t0_ = 0, prevT_ = 0;
    float u_[3] = {0, 0, 1};
    float bias_[3] = {0, 0, 0};
    float prevW_[3] = {0, 0, 0};
    bool havePrevW_ = false;
    float stillS_ = 0;
    float theta_ = 0, zeroOff_ = 0, sgn_ = 1.0f;
    float wf_ = 0, wfRate_ = 0;  // filtered swing rate and how fast it changes
    float cov_[6] = {0, 0, 0, 0, 0, 0};  // rotation rate covariance: xx xy xz yy yz zz
    float shaft_[3] = {1, 0, 0};         // the oar's own axis, in the stick's frame
    bool shaftValid_ = false;

    // Turn finding.
    int dir_ = 0;  // +1 angle rising, -1 falling, 0 not moving yet
    bool seeded_ = false, strongSeen_ = false;
    float lo_ = 0, hi_ = 0, extreme_ = 0;
    double extremeT_ = 0, crossT_ = -1;

    // Turns and the stroke built from them.
    bool haveLast_ = false;
    int lastKind_ = 0, catchKind_ = 0;  // +1 peak of the angle, -1 trough
    double lastT_ = 0;
    float lastTh_ = 0;
    float segAfter_[2] = {0, 0};  // average phase length after a peak, after a trough
    int segN_[2] = {0, 0};
    float arcEma_ = 60.0f;
    int arcN_ = 0;

    uint32_t strokes_ = 0;
    Stroke last_;
    bool haveFinish_ = false, haveCatch_ = false;
    double prevFinishT_ = 0, prevCatchT_ = 0;
    float rate_ = 0;

    bool midRefValid_ = false;
    int midN_ = 0;
    float midSum_ = 0, midRef_ = 0;

    // The blade.
    int refAxis_ = 1;
    float rollNow_ = NAN, elNow_ = NAN;
    double shapeT_[SHAPE_N] = {};
    float shapeEl_[SHAPE_N] = {}, shapeRoll_[SHAPE_N] = {};
    int shapeHead_ = 0, shapeCount_ = 0;
    bool squareValid_ = false;
    float squareRoll_ = 0, featherSgn_ = 1.0f;
    bool tiltKnown_ = false;
    float tiltSgn_ = 1.0f;

    // How the stick is mounted.
    Phase phase_;  // the last one that ended
    float dirEv_ = 0;  // + the peak of the angle is the catch, - the trough
    float endEv_ = 0;  // + the blade is at the positive end of the shaft
    bool dirLocked_ = false, endLocked_ = false;
    float bladeAxis_[3] = {0, 0, 0};  // the shaft when the blade end was last seen

    // The auto zero.
    bool autoZeroed_ = false;
    int azTurns_ = 0, azTurnsN_ = 0;
    float azM_[8][8] = {};  // running sum of v v', upper triangle
    bool azHavePrev_ = false, azFed_ = false;
    float azPw_[3] = {0, 0, 0}, azPf_[3] = {0, 0, 0};
    int azStrokes_ = 0;
    float azHist_[AUTO_STEADY] = {};
    int azHead_ = 0, azN_ = 0;
    float rho_[3] = {0, 0, 0}, rhoPrev_[3] = {0, 0, 0};  // where the stick sits, m from the pin
    int rhoN_ = 0;
    bool rhoKnown_ = false;
};

}  // namespace oartrack
