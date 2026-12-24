"""Checks the oar tracker of the StickS3 firmware against simulated rowing.

`Tracker` is a line-by-line port of stick/src/oar_tracker.h. Keep them in step.

The simulation turns a stick about the vertical pin like an oar: a drive from the catch to the finish, a
longer recovery, the blade feathering about the oar's own axis at the finish and squaring up before the
catch, a stick mounted at any angle, gyro bias and noise. It then compares what the tracker finds with
the known turning points. Pauses with the oar being handled, slow starts and a stick that is moved are
simulated too: they must not swap the catch and the finish or the two ends of the oar.

    python tools\\oar_sim.py              # a crew of sticks with known offsets, prints the errors
    python tools\\oar_sim.py --selftest   # the same, exits 1 when a tolerance is missed
    python tools\\oar_sim.py --plot       # needs matplotlib
"""
import argparse
import bisect
import math
import sys

import numpy as np

# ---------------------------------------------------------------- tracker (port of oar_tracker.h)

RATE_FILTER_HZ = 8.0
MIN_ARC_DEG = 15.0
STRONG_DPS = 20.0
MIN_PHASE_S = 0.15
MAX_PHASE_S = 6.0
MID_LEARN_STROKES = 4
MID_GAIN = 0.5
MID_MAX_ERR_DEG = 35.0
CENTRIPETAL_DPS = 15.0
TANGENTIAL_DPS2 = 50.0
SHAPE_N = 1200
FEATHER_MIN_DEG = 30.0
TURN_SEARCH_S = 0.3
TILT_SIDE_DEG = 1.0
REAL_ARC_DEG = 45.0
REAL_FEATHER_DEG = 45.0
DIR_VOTE_MAX = 0.7
DIR_HINT = 0.2
DIR_LOCK = 1.5
DIR_MAX = 4.0
END_VOTE_MAX = 8.0
END_LOCK = 12.0
END_MAX = 24.0
SQUARE_GAIN = 0.3
AUTO_TAU_S = 40.0
AUTO_MIN_STROKES = 12
AUTO_STEADY = 4
AUTO_STEADY_DEG = 2.0
AUTO_MAX_RHO_M = 2.5
AUTO_RHO_STEADY_M = 0.05
AUTO_GAIN = 0.3
G = 9.81
NAN = float("nan")


class Stroke:
    def __init__(self, no, catch_t, finish_t, catch_deg, finish_deg, recovery_s):
        self.no = no
        self.catch_t = catch_t
        self.finish_t = finish_t
        self.catch_deg = catch_deg
        self.finish_deg = finish_deg
        self.recovery_s = recovery_s
        self.feather_deg = NAN
        self.feather_s = NAN
        self.square_s = NAN
        self.drive_tilt_deg = NAN
        self.recovery_tilt_deg = NAN


def _norm(v):
    return math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _wrap180(d):
    return d - 360.0 * math.floor((d + 180.0) / 360.0)


def _cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def _solve3(a, b):
    """x with a x = b for a 3x3 a, by Cramer's rule. None when a is (nearly) singular."""
    def det(m):
        return (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
    d = det(a)
    scale = abs(a[0][0] * a[1][1] * a[2][2])
    if scale <= 0 or abs(d) < 1e-6 * scale:
        return None
    x = [0.0, 0.0, 0.0]
    for c in range(3):
        m = [[b[r] if k == c else a[r][k] for k in range(3)] for r in range(3)]
        x[c] = det(m) / d
    return x


def _limit(x, m):
    return -m if x < -m else (m if x > m else x)


class Phase:
    """One phase of the stroke, from turn to turn."""
    def __init__(self, kind=0, a=0.0, b=0.0, arc=0.0):
        self.kind = kind
        self.a = a
        self.b = b
        self.arc = arc
        self.shape = False
        self.el = self.roll = 0.0


class Tracker:
    def __init__(self):
        self.started = False
        self.have_u = False
        self.still_ = False
        self.zeroed_ = False
        self.t0 = 0.0
        self.prev_t = 0.0
        self.u = [0.0, 0.0, 1.0]
        self.bias = [0.0, 0.0, 0.0]
        self.prev_w = [0.0, 0.0, 0.0]
        self.have_prev_w = False
        self.still_s = 0.0
        self.theta = 0.0
        self.zero_off = 0.0
        self.sgn = 1.0
        self.wf = 0.0
        self.wf_rate = 0.0
        self.cov = [0.0] * 6
        self.shaft = [1.0, 0.0, 0.0]
        self.shaft_valid = False

        self.dir = 0
        self.seeded = False
        self.strong_seen = False
        self.lo = self.hi = self.extreme = 0.0
        self.extreme_t = 0.0
        self.cross_t = -1.0

        self.have_last = False
        self.last_kind = 0
        self.catch_kind = 0
        self.last_t = 0.0
        self.last_th = 0.0
        self.seg_after = [0.0, 0.0]
        self.seg_n = [0, 0]
        self.arc_ema = 60.0
        self.arc_n = 0

        self.strokes = 0
        self.last = None
        self.history = []
        self.have_finish = False
        self.have_catch = False
        self.prev_finish_t = 0.0
        self.prev_catch_t = 0.0
        self.rate = 0.0

        self.mid_ref_valid = False
        self.mid_n = 0
        self.mid_sum = 0.0
        self.mid_ref = 0.0

        self.ref_axis = 1
        self.roll_now = NAN
        self.el_now = NAN
        self.shape_t = [0.0] * SHAPE_N
        self.shape_el = [0.0] * SHAPE_N
        self.shape_roll = [0.0] * SHAPE_N
        self.shape_head = 0
        self.shape_count = 0
        self.square_valid = False
        self.square_roll = 0.0
        self.feather_sgn = 1.0
        self.tilt_known = False
        self.tilt_sgn = 1.0

        self.phase = Phase()
        self.dir_ev = 0.0
        self.end_ev = 0.0
        self.dir_locked = self.end_locked = False
        self.blade_axis = [0.0, 0.0, 0.0]

        self.auto_zeroed = False
        self.az_turns = self.az_turns_n = 0
        self.az_m = [[0.0] * 8 for _ in range(8)]
        self.az_have_prev = False
        self.az_pw = [0.0, 0.0, 0.0]
        self.az_pf = [0.0, 0.0, 0.0]
        self.az_fed = False
        self.az_strokes = 0
        self.az_deg = NAN
        self.az_hist = [0.0] * AUTO_STEADY
        self.az_head = 0
        self.az_n = 0
        self.rho = [0.0, 0.0, 0.0]
        self.rho_prev = [0.0, 0.0, 0.0]
        self.rho_n = 0
        self.rho_known = False

    def update(self, t, a, w):
        if not self.started:
            self.started = True
            self.t0 = self.prev_t = t
            m = _norm(a)
            if m < 0.5:
                return
            self.u = [a[i] / m for i in range(3)]
            self.have_u = True
            return
        t_prev = self.prev_t
        dtd = t - t_prev
        self.prev_t = t
        if not self.have_u:
            m = _norm(a)
            if m < 0.5:
                return
            self.u = [a[i] / m for i in range(3)]
            self.have_u = True
            return
        if dtd <= 0:
            return
        dt = 0.1 if dtd > 0.1 else dtd

        m = _norm(a)
        # The IMU samples the rate at an instant; the step since the last sample turned at about the mean.
        wnow = [w[i] - self.bias[i] for i in range(3)]
        pw = self.prev_w if self.have_prev_w else wnow
        wc = [0.5 * (wnow[i] + pw[i]) for i in range(3)]
        self.prev_w, self.have_prev_w = wnow, True
        quiet = _norm(wc) < 3.0 and abs(m - 1.0) < 0.05
        self.still_s = self.still_s + dt if quiet else 0.0
        self.still_ = self.still_s > 0.5
        if self.still_:
            k = dt / (0.5 if (t - self.t0) < 10.0 else 5.0)
            for i in range(3):
                self.bias[i] += (w[i] - self.bias[i]) * k

        d2r = 0.017453292
        u = self.u
        wn = _norm(wc)
        if wn > 1e-3:
            phi = wn * d2r * dt
            n = [wc[0] / wn, wc[1] / wn, wc[2] / wn]
            cp, sp = math.cos(phi), math.sin(phi)
            nu = n[0] * u[0] + n[1] * u[1] + n[2] * u[2]
            cr = [n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0]]
            for i in range(3):
                u[i] = u[i] * cp - cr[i] * sp + n[i] * nu * (1.0 - cp)
        lever = self.rho_known and not quiet
        g = a
        if lever:
            # Where the stick sits on the oar is known: take the oar's own swing out of the accelerometer.
            # What is left is gravity and the boat, whose surge comes and goes within every stroke.
            rho = self.rho
            wr = [wnow[i] * d2r for i in range(3)]
            al = [(wnow[i] - pw[i]) * d2r / dt for i in range(3)]
            c1 = _cross(al, rho)
            c2 = _cross(wr, _cross(wr, rho))
            g = [a[i] - (c1[i] + c2[i]) / G for i in range(3)]
            m = _norm(g)
        if abs(m - 1.0) < 0.1:
            k = dt / (0.3 if quiet else 3.0)
            du = [k * (g[i] / m - u[i]) for i in range(3)]
            sh = self.shaft
            if self.shaft_valid and not quiet and not lever:
                h = [u[1] * sh[2] - u[2] * sh[1], u[2] * sh[0] - u[0] * sh[2], u[0] * sh[1] - u[1] * sh[0]]
                hn = _norm(h)
                if hn > 0.3:
                    h = [x / hn for x in h]
                    ws, wa = self.wf / CENTRIPETAL_DPS, self.wf_rate / TANGENTIAL_DPS2
                    ws, wa = ws * ws, wa * wa
                    gs, gh = 1.0 / (1.0 + ws * ws), 1.0 / (1.0 + wa * wa)
                    ds, dh = _dot(du, sh), _dot(du, h)
                    for i in range(3):
                        du[i] += (gs - 1.0) * ds * sh[i] + (gh - 1.0) * dh * h[i]
            for i in range(3):
                u[i] += du[i]
        un = _norm(u)
        for i in range(3):
            u[i] /= un

        self._learn_shaft(wc, wn, dt)
        yaw = wc[0] * u[0] + wc[1] * u[1] + wc[2] * u[2]
        sh = self.shaft
        su = sh[0] * u[0] + sh[1] * u[1] + sh[2] * u[2]
        if self.shaft_valid and abs(su) < 0.35:
            ws = wc[0] * sh[0] + wc[1] * sh[1] + wc[2] * sh[2]
            den = 1.0 - su * su
            if den < 0.5:
                den = 0.5
            yaw = (yaw - su * ws) / den
        self.theta += yaw * dt
        self._note_shape(t, su)
        self._note_boat(t, a, wnow, su, dt)
        alpha = 1.0 - math.exp(-6.2831853 * RATE_FILTER_HZ * dt)
        prev_wf = self.wf
        self.wf += (yaw - self.wf) * alpha
        self.wf_rate = (self.wf - prev_wf) / dt
        self._detect(t, t_prev, prev_wf)

    def zero(self):
        self.zero_off = self.theta
        self.zeroed_ = True
        self.mid_ref_valid = False
        self.mid_n = 0
        self.mid_sum = 0.0

    def angle_deg(self):
        return self.sgn * (self.theta - self.zero_off)

    def zeroed(self):
        return self.zeroed_ or self.auto_zeroed

    def feather_now_deg(self):
        if not self.square_valid or math.isnan(self.roll_now):
            return NAN
        return self.feather_sgn * _wrap180(self.roll_now - self.square_roll)

    def tilt_now_deg(self):
        return self.tilt_sgn * self.el_now if self.tilt_known and not math.isnan(self.el_now) else NAN

    def _note_boat(self, t, a, wc, su, dt):
        d2r = 0.017453292
        w = [wc[0] * d2r, wc[1] * d2r, wc[2] * d2r]
        have, pw, pf = self.az_have_prev, self.az_pw, self.az_pf
        self.az_pw = w
        self.az_pf = [a[0], a[1], a[2]]
        self.az_have_prev = True
        rowing = self.have_catch and t - self.prev_catch_t < MAX_PHASE_S
        if not have or not rowing or not self.shaft_valid or abs(su) >= 0.35:
            return
        u, sh = self.u, self.shaft
        sh_h = [sh[i] - su * u[i] for i in range(3)]
        n = _norm(sh_h)
        sh_h = [x / n for x in sh_h]
        tt = _cross(u, sh_h)
        c, s = math.cos(self.theta * d2r), math.sin(self.theta * d2r)
        e1 = [c * sh_h[i] - s * tt[i] for i in range(3)]
        e2 = [s * sh_h[i] + c * tt[i] for i in range(3)]
        wm = [0.5 * (w[i] + pw[i]) for i in range(3)]
        al = [(w[i] - pw[i]) / dt for i in range(3)]
        fm = [0.5 * G * (a[i] + pf[i]) for i in range(3)]
        ww = _dot(wm, wm)
        v = [_dot(fm, e1), _dot(fm, e2)]
        for e in (e1, e2):
            q = _cross(e, al)
            we = _dot(wm, e)
            for i in range(3):
                v.append(-(q[i] + wm[i] * we - e[i] * ww))
        k = dt / AUTO_TAU_S
        m = self.az_m
        for i in range(8):
            for j in range(i, 8):
                m[i][j] += k * (v[i] * v[j] - m[i][j])
        self.az_fed = True

    def _solve_boat(self):
        d2r = 0.017453292
        m = self.az_m
        res = [0.0] * 180
        kmin = 0
        best_rho = None
        for k in range(180):
            c, s = math.cos(k * d2r), math.sin(k * d2r)
            rows = [[(0, c), (1, s)], [(2, c), (5, s)], [(3, c), (6, s)], [(4, c), (7, s)]]
            nm = [[0.0] * 4 for _ in range(4)]
            for p in range(4):
                for q in range(p, 4):
                    acc = 0.0
                    for i, ci in rows[p]:
                        for j, cj in rows[q]:
                            acc += ci * cj * (m[i][j] if i <= j else m[j][i])
                    nm[p][q] = nm[q][p] = acc
            b = [nm[1][0], nm[2][0], nm[3][0]]
            rho = _solve3([nm[1][1:], nm[2][1:], nm[3][1:]], b)
            if rho is None:
                return NAN, None
            res[k] = nm[0][0] - _dot(b, rho)
            if k == 0 or res[k] < res[kmin]:
                kmin = k
                best_rho = [-x for x in rho]
        r0, r1, r2 = res[(kmin + 179) % 180], res[kmin], res[(kmin + 1) % 180]
        den = r0 - 2 * r1 + r2
        off = 0.5 * (r0 - r2) / den if den > 0 else 0.0
        return (kmin + off) % 180.0, best_rho

    def _auto_zero(self, cth, fth):
        mid = 0.5 * (cth + fth)
        if self.auto_zeroed and not self.zeroed_:
            delta = mid - self.zero_off
            turns = round(delta / 180.0)
            if not 45 <= abs(cth - fth) <= 130 or abs(delta - turns * 180.0) > 40:
                turns = 0
            if turns != self.az_turns:
                self.az_turns_n = 0
            self.az_turns = turns
            if turns:
                self.az_turns_n += 1
                if self.az_turns_n >= AUTO_STEADY:
                    self.zero_off += turns * 180.0
                    self.az_turns_n = 0
        if self.az_fed:
            self.az_strokes += 1
        if self.az_strokes < AUTO_MIN_STROKES:
            return
        best, rho = self._solve_boat()
        if math.isnan(best) or _norm(rho) > AUTO_MAX_RHO_M:
            self.az_n = 0
            self.rho_n = 0
            return
        d = [rho[i] - self.rho_prev[i] for i in range(3)]
        self.rho_n = self.rho_n + 1 if _norm(d) < AUTO_RHO_STEADY_M else 0
        self.rho_prev = rho
        if self.rho_n >= AUTO_STEADY:
            self.rho = rho
            self.rho_known = True

        self.az_hist[self.az_head] = best
        self.az_head = (self.az_head + 1) % AUTO_STEADY
        if self.az_n < AUTO_STEADY:
            self.az_n += 1
            return
        for x in self.az_hist:
            if abs(_wrap180(2.0 * (x - best)) * 0.5) > AUTO_STEADY_DEG:
                return
        self.az_deg = best
        if self.zeroed_:
            return
        ref = self.zero_off if self.auto_zeroed else mid
        z = best + 180.0 * round((ref - best) / 180.0)
        if self.auto_zeroed:
            self.zero_off += AUTO_GAIN * (z - self.zero_off)
        else:
            self.zero_off = z
            self.auto_zeroed = True

    def _note_shape(self, t, su):
        r2d = 57.29578
        self.el_now = self.roll_now = NAN
        sh = self.shaft
        if self.shaft_valid:
            if abs(sh[self.ref_axis]) > 0.8:
                k = 0
                for i in range(1, 3):
                    if abs(sh[i]) < abs(sh[k]):
                        k = i
                self.ref_axis = k
                self.square_valid = False
            es = sh[self.ref_axis]
            r = [-es * sh[0], -es * sh[1], -es * sh[2]]
            r[self.ref_axis] += 1.0
            rn = _norm(r)
            r = [x / rn for x in r]
            q = [sh[1] * r[2] - sh[2] * r[1], sh[2] * r[0] - sh[0] * r[2], sh[0] * r[1] - sh[1] * r[0]]
            u = self.u
            self.roll_now = math.atan2(_dot(u, q), _dot(u, r)) * r2d
            self.el_now = math.asin(max(-1.0, min(1.0, su))) * r2d
        i = self.shape_head
        self.shape_t[i] = t
        self.shape_el[i] = self.el_now
        self.shape_roll[i] = self.roll_now
        self.shape_head = (i + 1) % SHAPE_N
        if self.shape_count < SHAPE_N:
            self.shape_count += 1

    def _shape_at(self, k):
        return (self.shape_head - self.shape_count + k + SHAPE_N) % SHAPE_N

    def _crossing(self, a, b, square, sgn, full, up):
        half = 0.5 * full
        found = NAN
        have_prev = False
        pt = pd = 0.0
        for k in range(self.shape_count):
            i = self._shape_at(k)
            t = self.shape_t[i]
            if t < a or t > b or math.isnan(self.shape_roll[i]):
                have_prev = False
                continue
            d = sgn * _wrap180(self.shape_roll[i] - square)
            if have_prev:
                cross = (pd < half and d >= half) if up else (pd >= half and d < half)
                if cross:
                    f = (half - pd) / (d - pd)
                    found = pt + (t - pt) * f
                    if up:
                        return found
            have_prev = True
            pt = t
            pd = d
        return found

    def _measure_blade(self, s, ct, ft):
        d2r, r2d = 0.017453292, 57.29578
        d = ft - ct
        a, b = ct + 0.25 * d, ft - 0.25 * d
        el_sum = cs = sn = 0.0
        n = 0
        for k in range(self.shape_count):
            i = self._shape_at(k)
            if self.shape_t[i] < a or self.shape_t[i] > b or math.isnan(self.shape_roll[i]):
                continue
            el_sum += self.shape_el[i]
            cs += math.cos(self.shape_roll[i] * d2r)
            sn += math.sin(self.shape_roll[i] * d2r)
            n += 1
        if n < 5:
            return
        square = math.atan2(sn, cs) * r2d
        drive_el = el_sum / n
        if s.recovery_s <= 0:
            return

        pf = ct - s.recovery_s
        ra, rb = pf + s.recovery_s / 3.0, ct - s.recovery_s / 3.0
        rec_el = rcs = rsn = 0.0
        mn = 0
        for k in range(self.shape_count):
            i = self._shape_at(k)
            t = self.shape_t[i]
            if t < ra or t > rb or math.isnan(self.shape_roll[i]):
                continue
            rec_el += self.shape_el[i]
            rcs += math.cos(self.shape_roll[i] * d2r)
            rsn += math.sin(self.shape_roll[i] * d2r)
            mn += 1
        if mn < 3:
            return
        rec_el /= mn

        if self.tilt_known:
            s.drive_tilt_deg = self.tilt_sgn * drive_el
            s.recovery_tilt_deg = self.tilt_sgn * rec_el

        turn = _wrap180(math.atan2(rsn, rcs) * r2d - square)
        full = abs(turn)
        sgn = 1.0 if turn >= 0 else -1.0
        s.feather_deg = full
        if full < FEATHER_MIN_DEG:
            return
        # One odd stroke does not move square far.
        if self.square_valid and self.dir_locked:
            self.square_roll += SQUARE_GAIN * _wrap180(square - self.square_roll)
        else:
            self.square_roll = square
        self.feather_sgn = sgn
        self.square_valid = True
        tf = self._crossing(pf - TURN_SEARCH_S, ct, square, sgn, full, True)
        ts = self._crossing(pf, ct + TURN_SEARCH_S, square, sgn, full, False)
        if not math.isnan(tf):
            s.feather_s = tf - pf
        if not math.isnan(ts):
            s.square_s = ct - ts

    def _learn_shaft(self, wc, wn, dt):
        c, sh = self.cov, self.shaft
        if wn > 5.0:
            k = dt / 20.0
            keep = 1.0 - k
            kw = k * wn * wn * 1e-4  # weighted by the rate squared: the feathering stands out even more
            c[0] = keep * c[0] + kw * wc[0] * wc[0]
            c[1] = keep * c[1] + kw * wc[0] * wc[1]
            c[2] = keep * c[2] + kw * wc[0] * wc[2]
            c[3] = keep * c[3] + kw * wc[1] * wc[1]
            c[4] = keep * c[4] + kw * wc[1] * wc[2]
            c[5] = keep * c[5] + kw * wc[2] * wc[2]
        v = [c[0] * sh[0] + c[1] * sh[1] + c[2] * sh[2],
             c[1] * sh[0] + c[3] * sh[1] + c[4] * sh[2],
             c[2] * sh[0] + c[4] * sh[1] + c[5] * sh[2]]
        vn = _norm(v)
        if vn < 1e-3:
            return
        for i in range(3):
            sh[i] = v[i] / vn
        # The axis has no direction of its own. After other movements it must not come back end for end.
        if self.end_locked and _dot(sh, self.blade_axis) < 0:
            for i in range(3):
                sh[i] = -sh[i]
        trace = c[0] + c[3] + c[5]
        lam = sh[0] * v[0] + sh[1] * v[1] + sh[2] * v[2]
        self.shaft_valid = trace > 2000.0 and lam > 0.65 * trace

    def _detect(self, t, t_prev, prev_wf):
        h = 0.15 * self.arc_ema
        h = 6.0 if h < 6.0 else (15.0 if h > 15.0 else h)

        if self.dir == 0:
            if not self.seeded:
                self.seeded = True
                self.lo = self.hi = self.theta
            if self.theta > self.hi:
                self.hi = self.theta
            if self.theta < self.lo:
                self.lo = self.theta
            if self.theta > self.lo + 2 * h:
                self._start_dir(+1)
            elif self.theta < self.hi - 2 * h:
                self._start_dir(-1)
            return

        s = float(self.dir)
        if s * (self.theta - self.extreme) >= 0:
            self.extreme = self.theta
            self.extreme_t = t
        if s * self.wf >= STRONG_DPS:
            self.strong_seen = True
            self.cross_t = -1.0
        elif self.strong_seen and self.cross_t < 0 and s * self.wf <= 0:
            d = prev_wf - self.wf
            f = prev_wf / d if d != 0 else 1.0
            self.cross_t = t_prev + (t - t_prev) * f
        if s * (self.extreme - self.theta) >= h:
            turn_t = self.cross_t - 1.0 / (6.2831853 * RATE_FILTER_HZ) if self.cross_t >= 0 else self.extreme_t
            if self.have_last and turn_t < self.last_t:
                turn_t = self.extreme_t
            self._confirm(self.dir, self.extreme, turn_t)
            self.dir = -self.dir
            self.extreme = self.theta
            self.extreme_t = t
            self.strong_seen = False
            self.cross_t = -1.0

    def _start_dir(self, d):
        self.dir = d
        self.extreme = self.theta
        self.extreme_t = self.prev_t
        self.strong_seen = False
        self.cross_t = -1.0

    def _confirm(self, kind, th, tt):
        pending = 0.0
        if self.have_last and self.last_kind == -kind:
            if abs(th - self.last_th) < MIN_ARC_DEG:
                return
            seg = tt - self.last_t
            if seg < MIN_PHASE_S or seg > MAX_PHASE_S:
                self.have_last = False
            else:
                idx = 0 if self.last_kind > 0 else 1
                if self.seg_n[idx]:
                    self.seg_after[idx] = 0.7 * self.seg_after[idx] + 0.3 * seg
                else:
                    self.seg_after[idx] = seg
                if self.seg_n[idx] < 100:
                    self.seg_n[idx] += 1
                arc = abs(th - self.last_th)
                self.arc_ema = 0.7 * self.arc_ema + 0.3 * arc if self.arc_n else arc
                self.arc_n += 1
                self._learn_mounting(self.last_t, tt, arc)
                if self.catch_kind != 0 and kind != self.catch_kind:
                    pending = self._emit(self.last_t, self.last_th, tt, th)
        self.last_kind = kind
        self.last_t = tt
        self.last_th = th
        self.have_last = True
        if pending != 0:
            self.theta += pending
            self.last_th += pending

    def _phase_shape(self, p):
        d2r, r2d = 0.017453292, 57.29578
        d = p.b - p.a
        a, b = p.a + 0.25 * d, p.b - 0.25 * d
        el = cs = sn = 0.0
        n = 0
        for k in range(self.shape_count):
            i = self._shape_at(k)
            if self.shape_t[i] < a or self.shape_t[i] > b or math.isnan(self.shape_roll[i]):
                continue
            el += self.shape_el[i]
            cs += math.cos(self.shape_roll[i] * d2r)
            sn += math.sin(self.shape_roll[i] * d2r)
            n += 1
        p.shape = n >= 5
        if not p.shape:
            return
        p.el = el / n
        p.roll = math.atan2(sn, cs) * r2d

    def _turned_share(self, p, other):
        n = m = 0
        for k in range(self.shape_count):
            i = self._shape_at(k)
            if self.shape_t[i] < p.a or self.shape_t[i] > p.b or math.isnan(self.shape_roll[i]):
                continue
            n += 1
            if abs(_wrap180(self.shape_roll[i] - other)) < abs(_wrap180(self.shape_roll[i] - p.roll)):
                m += 1
        return m / n if n else 0.0

    def _learn_mounting(self, a, b, arc):
        now = Phase(self.last_kind, a, b, arc)
        self._phase_shape(now)
        p = self.phase
        self.phase = now
        # Until real strokes have been seen the length of the phases has to do.
        if not self.dir_locked and abs(self.dir_ev) <= DIR_HINT:
            self._classify()
        if p.kind != -now.kind or abs(p.b - a) > 0.01 or not p.shape or not now.shape:
            return
        if p.arc < REAL_ARC_DEG or arc < REAL_ARC_DEG or abs(_wrap180(p.roll - now.roll)) < REAL_FEATHER_DEG:
            return

        # Two signs that this phase is the drive (+) or the one before it: it is the shorter one, and the
        # blade turned and squared up inside the other.
        r = _limit(math.log((p.b - p.a) / (b - a)), DIR_VOTE_MAX)
        if abs(r) <= 0.1:
            r = 0.0
        c = _limit(5.0 * (self._turned_share(p, now.roll) - self._turned_share(now, p.roll)), DIR_VOTE_MAX)
        self.dir_ev = _limit(self.dir_ev + (r + c) * now.kind, DIR_MAX)
        if abs(self.dir_ev) >= DIR_LOCK:
            self.dir_locked = True
        was = self.catch_kind
        if abs(self.dir_ev) >= (DIR_LOCK if self.dir_locked else DIR_HINT):
            self.catch_kind = 1 if self.dir_ev > 0 else -1
        if self.catch_kind == 0:
            return
        if was != 0 and was != self.catch_kind:
            # What was gathered so far had the drive and the recovery the wrong way round.
            self.end_ev = -self.end_ev
            self.square_valid = False

        # The blade end is lower in the drive than in the recovery.
        drive, rec = (now, p) if now.kind == self.catch_kind else (p, now)
        lift = _limit(rec.el - drive.el, END_VOTE_MAX)
        if abs(lift) < TILT_SIDE_DEG:
            return
        self.end_ev = _limit(self.end_ev + lift, END_MAX)
        if abs(self.end_ev) >= END_LOCK:
            self.end_locked = True
        if abs(self.end_ev) >= (END_LOCK if self.end_locked else TILT_SIDE_DEG):
            self.tilt_sgn = 1.0 if self.end_ev > 0 else -1.0
            self.tilt_known = True
        if self.end_locked:
            self.blade_axis = list(self.shaft)

    def _classify(self):
        if not self.seg_n[0] or not self.seg_n[1]:
            return
        if self.seg_after[0] < 0.9 * self.seg_after[1]:
            self.catch_kind = +1
        elif self.seg_after[1] < 0.9 * self.seg_after[0]:
            self.catch_kind = -1

    def _emit(self, ct, cth, ft, fth):
        if ft - ct < MIN_PHASE_S:
            return 0.0
        self.sgn = 1.0 if cth >= fth else -1.0
        self._auto_zero(cth, fth)
        recovery = 0.0
        if self.have_finish and 0.2 <= ct - self.prev_finish_t <= MAX_PHASE_S:
            recovery = ct - self.prev_finish_t
        s = Stroke((self.strokes + 1) & 255, ct, ft, self.sgn * (cth - self.zero_off),
                   self.sgn * (fth - self.zero_off), recovery)
        self._measure_blade(s, ct, ft)
        if self.have_catch and 0.8 < ct - self.prev_catch_t < MAX_PHASE_S * 1.5:
            self.rate = 60.0 / (ct - self.prev_catch_t)
        else:
            self.rate = 0.0
        self.prev_catch_t = ct
        self.have_catch = True
        self.prev_finish_t = ft
        self.have_finish = True
        self.strokes += 1
        self.last = s
        self.history.append(self.last)

        mid = 0.5 * (cth + fth)
        if not self.mid_ref_valid:
            self.mid_sum += mid
            self.mid_n += 1
            if self.mid_n >= MID_LEARN_STROKES:
                self.mid_ref = self.mid_sum / self.mid_n
                self.mid_ref_valid = True
            return 0.0
        err = mid - self.mid_ref
        if abs(err) > MID_MAX_ERR_DEG:
            self.mid_ref_valid = False
            self.mid_n = 0
            self.mid_sum = 0.0
            return 0.0
        return -MID_GAIN * err


# ---------------------------------------------------------------- simulation


def rot_x(a):
    c, s = math.cos(a), math.sin(a)
    return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])


def rot_y(a):
    c, s = math.cos(a), math.sin(a)
    return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])


def rot_z(a):
    c, s = math.cos(a), math.sin(a)
    return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])


class Rower:
    """One oar. Angle in degrees, positive towards the stern; the catch is at the angle's maximum."""

    FEATHER_RAMP_S = 0.18
    TILT_RAMP_S = 0.12

    def __init__(self, spm=24.0, drive_frac=0.38, catch_deg=55.0, finish_deg=-35.0, offset_s=0.0,
                 side=+1, feather_deg=90.0, drive_tilt_deg=-8.0, recovery_tilt_deg=-1.0, square_early_s=0.25):
        self.period = 60.0 / spm
        self.drive = self.period * drive_frac
        self.catch_deg = catch_deg
        self.finish_deg = finish_deg
        self.offset = offset_s
        self.side = side  # +1: the angle as the stick turns about up, -1: the mirror (bow side / other mounting)
        self.feather_deg = feather_deg
        self.feather = math.radians(feather_deg)
        self.drive_tilt_deg = drive_tilt_deg  # the shaft's tilt, blade end up positive
        self.recovery_tilt_deg = recovery_tilt_deg
        self.square_early_s = square_early_s  # the blade is square again this long before the catch

    # Where the blade's turn and tilt are half way, against the catch and finish.
    def true_square_s(self):
        return self.square_early_s + self.FEATHER_RAMP_S / 2

    def true_feather_s(self):
        return self.FEATHER_RAMP_S / 2

    def tilt(self, t):
        """The shaft's tilt in degrees: the blade drops at the catch and comes up at the finish."""
        def s(z):
            return 0.0 if z <= -0.5 else 1.0 if z >= 0.5 else 0.5 - 0.5 * math.cos(math.pi * (z + 0.5))
        p = self.phase(t)
        ramp = self.TILT_RAMP_S
        if p > (self.drive + self.period) / 2:
            w = s((p - self.period) / ramp)
        else:
            w = s(p / ramp) * (1 - s((p - self.drive) / ramp))
        return self.recovery_tilt_deg + (self.drive_tilt_deg - self.recovery_tilt_deg) * w

    def phase(self, t):
        return ((t - self.offset) % self.period)

    def angle(self, t):
        p = self.phase(t)
        a, b = self.catch_deg, self.finish_deg
        if p < self.drive:  # drive, catch to finish
            return b + (a - b) * 0.5 * (1 + math.cos(math.pi * p / self.drive))
        r = (p - self.drive) / (self.period - self.drive)  # recovery
        return a + (b - a) * 0.5 * (1 + math.cos(math.pi * r))

    def feathering(self, t):
        """0 = blade square (drive), feather at the finish, back before the catch."""
        p = self.phase(t)
        ramp = self.FEATHER_RAMP_S
        if p < self.drive:
            return 0.0
        q = p - self.drive
        end = self.period - self.drive - self.square_early_s
        if q < ramp:
            return self.feather * 0.5 * (1 - math.cos(math.pi * q / ramp))
        if q >= end:
            return 0.0
        if q > end - ramp:
            return self.feather * 0.5 * (1 + math.cos(math.pi * (q - (end - ramp)) / ramp))
        return self.feather

    def true_turns(self, t_end):
        out = []
        k = 0
        while True:
            c = self.offset + k * self.period
            if c > t_end:
                break
            out.append((c, c + self.drive))
            k += 1
        return out


class ScriptedRower(Rower):
    """Strokes that differ: (drive s, recovery s, catch deg, finish deg, feather deg, drive tilt, recovery
    tilt, rowing). `rowing` is False for the oar being handled, which is not checked."""

    def __init__(self, strokes, side=+1):
        super().__init__(side=side)
        self.list = strokes
        self.starts = []
        self.end = 0.0
        for s in strokes:
            self.starts.append(self.end)
            self.end += s[0] + s[1]
        self.catch_deg = strokes[0][2]

    @staticmethod
    def ramp(z):
        return 0.0 if z <= 0 else 1.0 if z >= 1 else 0.5 - 0.5 * math.cos(math.pi * z)

    def at(self, t):
        k = max(0, bisect.bisect_right(self.starts, t) - 1)
        return t - self.starts[k], self.list[max(0, k - 1)], self.list[k], self.list[min(k + 1, len(self.list) - 1)]

    def phase(self, t):  # stretched to the regular stroke, for the boat's surge
        p, _, s, _ = self.at(t)
        if p < s[0]:
            return p / s[0] * self.drive
        return self.drive + min(1.0, (p - s[0]) / s[1]) * (self.period - self.drive)

    def angle(self, t):
        p, _, s, after = self.at(t)
        if p < s[0]:
            return s[2] + (s[3] - s[2]) * self.ramp(p / s[0])
        return s[3] + (after[2] - s[3]) * self.ramp((p - s[0]) / s[1])

    def tilt(self, t):
        p, before, s, after = self.at(t)
        if t < 0:
            return s[5]
        w = self.TILT_RAMP_S
        if p < s[0] / 2:
            start = before[6] if self.starts[1] <= t else s[5]
            return start + (s[5] - start) * self.ramp(p / w + 0.5)
        if p < s[0] + s[1] / 2:
            return s[5] + (s[6] - s[5]) * self.ramp((p - s[0]) / w + 0.5)
        return s[6] + (after[5] - s[6]) * self.ramp((p - s[0] - s[1]) / w + 0.5)

    def feathering(self, t):
        p, _, s, _ = self.at(t)
        if p < s[0]:
            return 0.0
        q, ramp = p - s[0], self.FEATHER_RAMP_S
        return math.radians(s[4]) * (self.ramp(q / ramp) - self.ramp((q - s[1] + self.square_early_s + ramp) / ramp))


PRELUDE_S = 2.0  # from square to the first catch

def log_map(d):
    """Rotation vector of a rotation matrix."""
    c = (np.trace(d) - 1.0) * 0.5
    c = max(-1.0, min(1.0, c))
    ang = math.acos(c)
    v = np.array([d[2, 1] - d[1, 2], d[0, 2] - d[2, 0], d[1, 0] - d[0, 1]]) * 0.5
    sn = math.sin(ang)
    if sn < 1e-9:
        return v
    return v * (ang / sn)


def boat_surge(rower):
    """The boat's acceleration along its axis in m/s^2, as a function of time since the first catch: the
    check at the catch, the push of the drive, the crew sliding to the stern in the recovery. No mean."""
    def raw(p):
        a = -7.0 * math.exp(-((p - 0.04) / 0.06) ** 2) - 7.0 * math.exp(-((p - rower.period - 0.04) / 0.06) ** 2)
        if p < rower.drive:
            a += 4.0 * math.sin(math.pi * p / rower.drive)
        else:
            a += 1.0 * math.sin(math.pi * (p - rower.drive) / (rower.period - rower.drive))
        return a
    mean = np.mean([raw(rower.period * k / 400) for k in range(400)])
    return lambda tr: raw(rower.phase(tr)) - mean


def simulate(rower, seconds=90.0, fs=100.0, mount=(0.4, -0.7, 1.1), bias=(0.4, -0.3, 0.2), seed=1,
             gyro_noise=0.15, accel_noise=0.02, still_s=3.0, rho=(0.9, 0.0, 0.025), surge=1.0, sway=0.3):
    """The stick sits at `rho` (m) on the oar from the pin: along the shaft, and off its axis. The boat
    surges along its axis by `surge` times boat_surge() and sways sideways by `sway` m/s^2."""
    rng = np.random.default_rng(seed)
    r_mount = rot_z(mount[0]) @ rot_y(mount[1]) @ rot_x(mount[2])
    n = int(seconds * fs)
    dt = 1.0 / fs
    row0 = still_s + PRELUDE_S
    rho = np.array(rho)
    push = boat_surge(rower)

    def oar(t):
        # Still and square, then the approach to the first catch, then rowing. The shaft is the oar's x.
        if t < still_s:
            return np.eye(3)
        if t < row0:
            x = 0.5 * (1 - math.cos(math.pi * (t - still_s) / PRELUDE_S))
            th = math.radians(rower.catch_deg * rower.side * x)
            return rot_z(th) @ rot_y(-math.radians(rower.tilt(0.0) * x))
        tr = t - row0
        th = math.radians(rower.angle(tr) * rower.side)
        return rot_z(th) @ rot_y(-math.radians(rower.tilt(tr))) @ rot_x(rower.feathering(tr))

    def orient(t):
        return oar(t) @ r_mount

    def boat(t):
        # Square to the boat is the oar's x at zero, so the boat's axis is y.
        if t < row0:
            return np.zeros(3)
        tr = t - row0
        return np.array([sway * math.sin(2 * math.pi * 2 * tr / rower.period + 0.5), surge * push(tr), 0.0])

    ts, accs, gyros = [], [], []
    h = 0.002
    for i in range(n):
        t = i * dt
        r = orient(t)
        om = log_map(orient(t - h).T @ orient(t + h)) / (2 * h)  # body rate now, rad/s, as an IMU samples it
        kin = (oar(t + h) @ rho - 2 * oar(t) @ rho + oar(t - h) @ rho) / (h * h) + boat(t)
        acc = r.T @ (np.array([0.0, 0.0, 1.0]) + kin / 9.81)
        gy = np.degrees(om) + np.array(bias) + rng.normal(0, gyro_noise, 3)
        ac = acc + rng.normal(0, accel_noise, 3)
        ts.append(t)
        accs.append(ac)
        gyros.append(gy)
    return np.array(ts), np.array(accs), np.array(gyros)


def run(rower, zero=True, sim=None, **kw):
    """Rows the simulated stick through a tracker. With `zero` it is zeroed by hand while square, without
    it has to zero itself. `sim` reuses the output of simulate()."""
    ts, accs, gyros = sim if sim is not None else simulate(rower, **kw)
    tr = Tracker()
    still_s = kw.get("still_s", 3.0)
    angles = []
    zeroed = not zero
    tr.auto_from = None  # strokes counted when it zeroed itself
    for t, a, g in zip(ts, accs, gyros):
        if not zeroed and t >= still_s - 0.3:
            tr.zero()  # the oar is square to the boat
            zeroed = True
        tr.update(float(t), [float(x) for x in a], [float(x) for x in g])
        if tr.auto_zeroed and tr.auto_from is None:
            tr.auto_from = tr.strokes
        angles.append(tr.angle_deg())
    return tr, ts, np.array(angles), still_s + PRELUDE_S


def errors(rower, tr, still_s, skip=6):
    """Timing errors (ms) of catch and finish against the simulated turning points."""
    truth = [(c + still_s, f + still_s) for c, f in rower.true_turns(600)]
    ce, fe, ca, fa = [], [], [], []
    for s in tr.history[skip:]:
        k = min(range(len(truth)), key=lambda i: abs(truth[i][0] - s.catch_t))
        ce.append((s.catch_t - truth[k][0]) * 1000)
        fe.append((s.finish_t - truth[k][1]) * 1000)
        ca.append(s.catch_deg - rower.catch_deg)
        fa.append(s.finish_deg - rower.finish_deg)
    return np.array(ce), np.array(fe), np.array(ca), np.array(fa)


def blade_errors(rower, tr, skip=6):
    """Errors of the blade's turn (deg), its timing (ms) and the shaft's tilt (deg), per stroke."""
    out = {"feather": [], "feather_ms": [], "square_ms": [], "drive_tilt": [], "recovery_tilt": [], "travel": []}
    for s in tr.history[skip:]:
        out["feather"].append(s.feather_deg - rower.feather_deg)
        out["feather_ms"].append((s.feather_s - rower.true_feather_s()) * 1000)
        out["square_ms"].append((s.square_s - rower.true_square_s()) * 1000)
        out["drive_tilt"].append(s.drive_tilt_deg - rower.drive_tilt_deg)
        out["recovery_tilt"].append(s.recovery_tilt_deg - rower.recovery_tilt_deg)
        out["travel"].append((s.recovery_tilt_deg - s.drive_tilt_deg)
                             - (rower.recovery_tilt_deg - rower.drive_tilt_deg))
    return {k: np.array(v) for k, v in out.items()}


# The level of the shaft is only as good as "up", which the swing still pulls a little; how far the blade
# travels between drive and recovery is the difference of two tilts and much better.
BLADE_TOL = {"feather": 8.0, "feather_ms": 40.0, "square_ms": 40.0, "drive_tilt": 6.0, "recovery_tilt": 6.0,
             "travel": 1.5}


def report_blade(rower, tr):
    e = blade_errors(rower, tr)
    bad = []
    parts = []
    for k, tol in BLADE_TOL.items():
        v = e[k]
        missing = int(np.isnan(v).sum())
        ok = v[~np.isnan(v)]
        m = ok.mean() if len(ok) else float("nan")
        parts.append(f"{k} {m:+5.1f}" + (f" ({missing} unknown)" if missing else ""))
        if not len(ok) or abs(m) > tol or missing > len(v) // 5:
            bad.append(k)
    print("   blade: " + ", ".join(parts))
    return bad


AUTO_TOL_DEG = 10.0  # the boat's sway and what is left of the swing in "up" still turn the boat's axis a little
AUTO_BY_STROKE = 30


def report_auto(rower, tr, still_s):
    """The same rowing without a zero by hand: the stick has to find square from the boat's surge."""
    first = tr.auto_from
    if first is None:
        print("   auto zero: never zeroed")
        return False
    later = tr.history[max(first, len(tr.history) // 2):]
    ce, fe, ca, fa = errors(rower, type("T", (), {"history": later})(), still_s, skip=0)
    print(f"   auto zero: after stroke {first}, then catch {ca.mean():+5.1f} deg  finish {fa.mean():+5.1f} deg")
    ok = first <= AUTO_BY_STROKE and abs(ca.mean()) <= AUTO_TOL_DEG and abs(fa.mean()) <= AUTO_TOL_DEG
    if not ok:
        print("   -> auto zero out of tolerance")
    return ok


def report(name, rower, tr, still_s):
    ce, fe, ca, fa = errors(rower, tr, still_s)
    if not len(ce):
        print(f"{name}: no strokes found")
        return None
    print(f"{name:34s} strokes {tr.strokes:3d}  catch {ce.mean():+6.1f} ms (sd {ce.std():4.1f})  "
          f"finish {fe.mean():+6.1f} ms (sd {fe.std():4.1f})  catch {ca.mean():+5.1f} deg  finish {fa.mean():+5.1f} deg")
    return ce, fe, ca, fa


def check_zero_branch():
    # A wrong half turn must not stick, nor may an isolated handling
    # movement change branch. Exercise both sides and a manual override.
    for side in (-1, 1):
        tr = Tracker()
        tr.auto_zeroed = True
        tr.zero_off = 7 + side * 180
        for _ in range(AUTO_STEADY - 1):
            tr._auto_zero(7 + side * 55, 7 - side * 35)
        tr._auto_zero(10, 0)
        for _ in range(AUTO_STEADY - 1):
            tr._auto_zero(7 + side * 55, 7 - side * 35)
        assert tr.zero_off == 7 + side * 180
        tr._emit(1, 7 + side * 55, 2, 7 - side * 35)
        assert tr.zero_off == 7 and tr.last.catch_deg == 55 and tr.last.finish_deg == -35
        tr.theta = 7 + side * 180
        tr.zero()
        for _ in range(AUTO_STEADY + 1):
            tr._auto_zero(7 + side * 55, 7 - side * 35)
        assert tr.zero_off == tr.theta


ROW = (0.95, 1.55, 55, -35, 85, -8, -1, True)
REST = (0.95, 9.0, 55, -35, 85, -8, -1, True)      # a stroke, then a pause
HANDLING = (0.8, 1.3, 12, -13, 0, 4, -6, False)    # narrow, no feathering, the blade high in the "drive"
EVEN = (1.15, 1.12, 50, -32, 85, -7, -1, True)     # the drive as long as the recovery
SLOW = [(2.0 - 0.1 * i, 1.5, 50, -30, 85, -7, -1, True) for i in range(6)]  # longer than the recovery

# Name, strokes, is the stick turned round in the pause, most strokes swapped / with the wrong end up.
MOUNTING_CASES = [
    ("handling in a pause", [ROW] * 20 + [REST] + [HANDLING] * 12 + [ROW] * 12, False, 0, 0),
    ("handling before the first stroke", [HANDLING] * 12 + [ROW] * 12, False, 0, 0),
    ("slow start", SLOW + [ROW] * 12, False, 1, 0),
    ("handling and a slow start in a pause", [ROW] * 20 + [REST] + [HANDLING] * 5 + SLOW + [ROW] * 8, False, 0, 0),
    ("drive as long as the recovery", [ROW] * 15 + [REST] + [EVEN] * 8 + [ROW] * 8, False, 0, 0),
    ("stick turned round in a pause", [ROW] * 20 + [REST] + [ROW] * 25, True, 1, 4),
]


def mounting_errors(strokes, turned, side, mount):
    """How many strokes have the catch and finish swapped, the wrong end up, or are missing, and whether the
    last ten are all right."""
    rower = ScriptedRower(strokes, side)
    row0 = 3.0 + PRELUDE_S
    ts, accs, gyros = mounting_sim(strokes, turned, side, mount)
    tr = Tracker()
    for t, a, g in zip(ts, accs, gyros):
        if not tr.zeroed_ and t >= 2.7:
            tr.zero()
        tr.update(float(t), [float(x) for x in a], [float(x) for x in g])
    marks = []
    for start, s in zip(rower.starts, strokes):
        c, f = row0 + start, row0 + start + s[0]
        if not s[7] or f > ts[-1] - 1.0:
            continue
        hit = [x for x in tr.history if abs(x.catch_t - c) < 0.25]
        if hit:
            marks.append("end" if hit[0].drive_tilt_deg > hit[0].recovery_tilt_deg else "ok")
        else:
            marks.append("swap" if any(abs(x.catch_t - f) < 0.25 for x in tr.history) else "missing")
    return marks.count("swap"), marks.count("end"), marks.count("missing"), all(m == "ok" for m in marks[-10:])


def mounting_sim(strokes, turned, side, mount):
    rower = ScriptedRower(strokes, side)
    ts, accs, gyros = simulate(rower, seconds=3.0 + PRELUDE_S + rower.end - 1.0, mount=mount,
                               rho=(0.9, 0.0, 0.025) if side > 0 else (-0.8, 0.02, 0.03))
    if turned:
        # The other way along the oar: half a turn about the vertical, in the stick's own frame.
        r = rot_z(mount[0]) @ rot_y(mount[1]) @ rot_x(mount[2])
        half = r.T @ rot_z(math.pi) @ r
        after = ts > 3.0 + PRELUDE_S + rower.starts[21] - 3.0
        accs[after] = accs[after] @ half
        gyros[after] = gyros[after] @ half
    return ts, accs, gyros


def report_mounting():
    """The catch and finish, and the two ends of the oar, must survive what happens around the rowing."""
    bad = 0
    for name, strokes, turned, max_swap, max_end in MOUNTING_CASES:
        for side, mount in ((+1, (0.4, -0.7, 1.1)), (-1, (2.0, 0.5, -0.4))):
            swap, end, missing, settled = mounting_errors(strokes, turned, side, mount)
            label = f"{name}, {'stroke' if side > 0 else 'bow'} side"
            print(f"{label:50s} swapped {swap}  wrong end up {end}  missing {missing}")
            if swap > max_swap or end > max_end or missing > 3 or not settled:
                print("   -> mounting out of tolerance")
                bad += 1
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--plot", action="store_true")
    ap.add_argument("--seconds", type=float, default=120.0)
    args = ap.parse_args()
    if args.selftest:
        check_zero_branch()

    # Every case has the boat surging and swaying and the stick some way along the oar and off its axis.
    cases = [
        ("stroke side, 24 spm", Rower(spm=24, offset_s=0.00, side=+1), dict(mount=(0.4, -0.7, 1.1))),
        ("bow side (mirrored), 24 spm", Rower(spm=24, offset_s=0.00, side=-1),
         dict(mount=(2.0, 0.5, -0.4), rho=(-0.7, 0.02, 0.03))),
        ("seat 3, 40 ms late, 24 spm", Rower(spm=24, offset_s=0.04, side=+1),
         dict(mount=(-1.2, 0.3, 2.2), rho=(1.4, 0.0, -0.03))),
        ("seat 4, 30 ms early, 24 spm", Rower(spm=24, offset_s=-0.03, side=-1), dict(mount=(0.1, 1.0, 0.6))),
        ("rate 18 spm", Rower(spm=18, offset_s=0.0), dict()),
        ("rate 32 spm", Rower(spm=32, drive_frac=0.45, catch_deg=50, finish_deg=-30), dict()),
        ("small arc 60 deg", Rower(spm=22, catch_deg=35, finish_deg=-25), dict()),
        ("big bias 1.5 dps", Rower(spm=24), dict(bias=(1.5, -1.0, 0.8))),
        ("half the surge", Rower(spm=24), dict(surge=0.5)),
    ]
    bad = 0
    results = {}
    for i, (name, rower, kw) in enumerate(cases):
        sim = simulate(rower, seconds=args.seconds, seed=i + 1, **kw)
        tr, ts, ang, still_s = run(rower, sim=sim, **kw)
        r = report(name, rower, tr, still_s)
        results[name] = (rower, tr, ts, ang, still_s)
        if r is None:
            bad += 1
            continue
        ce, fe, ca, fa = r
        # The errors are against the rower's own turning points, offset included: the tracker is not told it.
        if abs(ce.mean()) > 20 or ce.std() > 15 or abs(fe.mean()) > 20 or fe.std() > 15:
            print("   -> timing out of tolerance")
            bad += 1
        if abs(ca.mean()) > 12 or abs(fa.mean()) > 12:
            print("   -> angle out of tolerance")
            bad += 1
        blade_bad = report_blade(rower, tr)
        if blade_bad:
            print("   -> blade out of tolerance: " + ", ".join(blade_bad))
            bad += 1
        if not report_auto(rower, run(rower, zero=False, sim=sim, **kw)[0], still_s):
            bad += 1

    # Togetherness between two sticks: the difference of their catches should come out as the offset.
    a = results["stroke side, 24 spm"][1].history
    b = results["seat 3, 40 ms late, 24 spm"][1].history
    diffs = []
    for s in b[6:]:
        k = min(a, key=lambda x: abs(x.catch_t - s.catch_t))
        diffs.append((s.catch_t - k.catch_t) * 1000)
    if diffs:
        print(f"seat 3 against stroke seat: {np.mean(diffs):+.1f} ms (true +40)  sd {np.std(diffs):.1f}")
        if abs(np.mean(diffs) - 40) > 20:
            print("   -> offset out of tolerance")
            bad += 1

    bad += report_mounting()

    if args.plot:
        import matplotlib.pyplot as plt
        rower, tr, ts, ang, still_s = results["stroke side, 24 spm"]
        plt.plot(ts, ang, label="angle (tracker)")
        for s in tr.history:
            plt.axvline(s.catch_t, color="g", lw=0.5)
            plt.axvline(s.finish_t, color="c", lw=0.5)
        plt.xlim(still_s, still_s + 15)
        plt.legend()
        plt.show()

    if args.selftest and bad:
        print(f"{bad} checks failed")
        sys.exit(1)
    print("ok" if not bad else f"{bad} checks failed")


if __name__ == "__main__":
    main()
