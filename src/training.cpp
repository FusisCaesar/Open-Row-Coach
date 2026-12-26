#include "training.h"

#include <limits.h>
#include <math.h>

namespace training {

namespace {

constexpr int MAX_LOOP = 4 * MAX_EFFORTS + 16;

double maxd(double a, double b) { return a > b ? a : b; }

int16_t clampTenths(double v) {
    if (v < 0) return 0;
    if (v > 32767) return 32767;
    return (int16_t)lround(v);
}

bool inRange(const Goal& g, long v) { return v >= g.lo && v <= g.hi; }

}  // namespace

Controller::Controller() = default;

void Controller::reset() {
    program_ = Program{};
    count_ = 0;
    idx_ = 0;
    phase_ = Phase::Idle;
    outcome_ = Outcome::None;
    leadCatches_ = 0;
    armUs_ = lastT_ = recoveryEndUs_ = doneUs_ = 0;
    lastResult_ = -1;
    last_ = Sensors{};
    totals_ = Totals{};
    live_ = Live{};
    gpsOk_ = hrOk_ = false;
    rateMPerUs_ = 0;
    hrHeld_ = 0;
    for (int i = 0; i < MAX_EFFORTS; i++) results_[i] = EffortResult{};
}

Err Controller::arm(const Program& program, int64_t nowUs, const Sensors& s) {
    Err e = validateProgram(program);
    if (e != Err::Ok) return e;
    PlannedEffort tmp[MAX_EFFORTS];
    int n = plan(program, tmp, MAX_EFFORTS);
    if (n < 1) return Err::TooManyEfforts;

    reset();
    program_ = program;
    count_ = n;
    for (int i = 0; i < n; i++) {
        plan_[i] = tmp[i];
        const Exercise& ex = program_.steps[tmp[i].step].exercise;
        EffortResult& r = results_[i];
        r.plan = tmp[i];
        r.type = ex.type;
        r.length = ex.length;
        r.primary.metric = ex.primary.metric;
        r.primary.lo = ex.primary.lo;
        r.primary.hi = ex.primary.hi;
        r.secondary.metric = ex.secondary.metric;
        r.secondary.lo = ex.secondary.lo;
        r.secondary.hi = ex.secondary.hi;
    }
    armUs_ = lastT_ = nowUs;
    last_ = s;
    phase_ = Phase::LeadIn;
    return Err::Ok;
}

int Controller::scoredEfforts() const {
    int n = 0;
    for (int i = 0; i < count_; i++)
        if (results_[i].status == Status::Complete) n++;
    return n;
}

bool Controller::nextEvent(int64_t a, int64_t limit, int64_t& at) const {
    if (phase_ == Phase::Recovery) {
        at = recoveryEndUs_;
    } else if (phase_ == Phase::Work) {
        const EffortResult& r = results_[idx_];
        if (r.type == LengthType::Seconds) {
            at = live_.startUs + (int64_t)r.length * 1000000;
        } else if (r.type == LengthType::Metres) {
            if (!gpsOk_ || rateMPerUs_ <= 0) return false;
            double rem = (double)r.length - live_.progressM;
            at = rem <= 0 ? a : a + (int64_t)ceil(rem / rateMPerUs_);
        } else {
            return false;
        }
    } else {
        return false;
    }
    if (at < a) at = a;
    return at <= limit;
}

void Controller::integrate(int64_t a, int64_t b) {
    if (b <= a) return;
    double dt = (double)(b - a) * 1e-6;
    double dist = gpsOk_ ? rateMPerUs_ * (double)(b - a) : 0;
    totals_.seconds += dt;
    totals_.metres += dist;
    if (phase_ != Phase::Work) return;

    live_.progressM += dist;
    live_.strokeM += dist;
    if (gpsOk_) {
        live_.gpsS += dt;
    } else {
        live_.gpsGapS += dt;
        live_.strokeBad = true;
    }
    const Exercise& ex = program_.steps[plan_[idx_].step].exercise;
    const Goal* goals[2] = {&ex.primary, &ex.secondary};
    if (hrOk_) {
        live_.hrS += dt;
        live_.hrSum += dt * hrHeld_;
        for (int g = 0; g < 2; g++) {
            if (goals[g]->metric != Metric::HeartRate) continue;
            live_.goalN[g] += dt;
            if (inRange(*goals[g], hrHeld_)) live_.goalIn[g] += dt;
        }
    } else {
        live_.hrGapS += dt;
    }
}

void Controller::advance(int64_t t, const Sensors& s) {
    if (t < lastT_) t = lastT_;
    if (!active()) {
        lastT_ = t;
        last_ = s;
        return;
    }
    int64_t gap = t - lastT_;
    bool fresh = gap <= SENSOR_STALE_US;
    gpsOk_ = fresh && last_.gpsValid && s.gpsValid;
    double d = gpsOk_ ? maxd(0, s.distanceM - last_.distanceM) : 0;
    rateMPerUs_ = gap > 0 ? d / (double)gap : 0;
    hrOk_ = fresh && last_.hrValid && last_.hr > 0;
    hrHeld_ = last_.hr;

    int64_t a = lastT_;
    for (int guard = 0; active() && guard < MAX_LOOP; guard++) {
        int64_t at;
        if (!nextEvent(a, t, at)) break;
        integrate(a, at);
        a = at;
        if (phase_ == Phase::Recovery) {
            startEffort(at);
        } else {
            endEffort(at, Status::Complete);
            afterEffort(at);
        }
    }
    if (active()) integrate(a, t);
    lastT_ = t;
    last_ = s;
}

void Controller::startEffort(int64_t t) {
    live_ = Live{};
    live_.startUs = t;
    phase_ = Phase::Work;
    results_[idx_].startUs = t;
}

void Controller::fillGoal(GoalResult& out, const Goal& g, int slot, const EffortResult& r) const {
    out.metric = g.metric;
    out.lo = g.lo;
    out.hi = g.hi;
    out.available = false;
    out.average = 0;
    out.samples = 0;
    out.percentInRange = 0;
    if (g.metric == Metric::None) return;
    double n = live_.goalN[slot];
    switch (g.metric) {
        case Metric::Split500:
            if (r.avgSplitS <= 0) return;
            out.average = clampTenths(r.avgSplitS * 10.0);
            break;
        case Metric::Rate:
            if (r.avgRate <= 0) return;
            out.average = clampTenths(r.avgRate * 10.0);
            break;
        case Metric::MetresPerStroke:
            if (live_.mpsN == 0) return;
            out.average = clampTenths(r.avgMetresPerStroke * 10.0);
            break;
        case Metric::HeartRate:
            if (live_.hrS <= 0) return;
            out.average = clampTenths(r.avgHr);
            break;
        default:
            return;
    }
    if (n <= 0) return;
    out.available = true;
    out.samples = (uint32_t)lround(n);
    out.percentInRange = (uint8_t)lround(100.0 * live_.goalIn[slot] / n);
}

void Controller::endEffort(int64_t t, Status status) {
    EffortResult& r = results_[idx_];
    r.status = status;
    r.endUs = t;
    r.seconds = (double)(t - live_.startUs) * 1e-6;
    r.metres = live_.progressM;
    if (status == Status::Complete && r.type == LengthType::Metres) r.metres = (double)r.length;
    r.strokes = live_.strokes;
    r.validStrokes = live_.validStrokes;
    r.gpsGapS = live_.gpsGapS;
    r.hrGapS = live_.hrGapS;
    r.hrSeconds = live_.hrS;
    r.avgSplitS = live_.progressM > 0 && live_.gpsS > 0 ? (float)(live_.gpsS * 500.0 / live_.progressM) : 0;
    r.avgRate = live_.rateT > 0 ? (float)(60.0 * live_.validStrokes / live_.rateT) : 0;
    r.avgMetresPerStroke = live_.mpsN ? (float)(live_.mpsSum / live_.mpsN) : 0;
    r.avgHr = live_.hrS > 0 ? (float)(live_.hrSum / live_.hrS) : 0;
    const Exercise& ex = program_.steps[plan_[idx_].step].exercise;
    fillGoal(r.primary, ex.primary, 0, r);
    fillGoal(r.secondary, ex.secondary, 1, r);

    totals_.workSeconds += r.seconds;
    totals_.workMetres += r.metres;
    totals_.workStrokes += r.strokes;
    lastResult_ = idx_;
}

void Controller::afterEffort(int64_t t) {
    if (idx_ + 1 >= count_) {
        finish(t, Outcome::Completed);
        return;
    }
    uint16_t rest = plan_[idx_].recoveryS;
    idx_++;
    if (rest == 0) {
        startEffort(t);
    } else {
        phase_ = Phase::Recovery;
        recoveryEndUs_ = t + (int64_t)rest * 1000000;
    }
}

void Controller::finish(int64_t t, Outcome outcome) {
    phase_ = Phase::Done;
    outcome_ = outcome;
    doneUs_ = t;
}

void Controller::applySample(double interval) {
    if (interval < MIN_STROKE_S || interval > MAX_STROKE_S) return;
    const Exercise& ex = program_.steps[plan_[idx_].step].exercise;
    const Goal* goals[2] = {&ex.primary, &ex.secondary};
    bool gpsGood = !live_.strokeBad;
    long rate = lround(600.0 / interval);
    live_.validStrokes++;
    live_.rateT += interval;
    if (gpsGood) {
        live_.mpsN++;
        live_.mpsSum += live_.strokeM;
    }
    for (int g = 0; g < 2; g++) {
        long v;
        switch (goals[g]->metric) {
            case Metric::Rate:
                v = rate;
                break;
            case Metric::Split500:
                if (!gpsGood) continue;
                v = live_.strokeM > 0 ? lround(5000.0 * interval / live_.strokeM) : LONG_MAX;
                break;
            case Metric::MetresPerStroke:
                if (!gpsGood) continue;
                v = lround(live_.strokeM * 10.0);
                break;
            default:
                continue;
        }
        live_.goalN[g] += 1;
        if (inRange(*goals[g], v)) live_.goalIn[g] += 1;
    }
}

void Controller::registerCatch(int64_t t) {
    if (live_.catches > 0) {
        applySample((double)(t - live_.lastCatchUs) * 1e-6);
        live_.strokes++;
    }
    live_.catches++;
    live_.lastCatchUs = t;
    live_.strokeM = 0;
    live_.strokeBad = false;

    const EffortResult& r = results_[idx_];
    if (r.type == LengthType::Strokes && live_.strokes >= r.length) {
        endEffort(t, Status::Complete);
        afterEffort(t);
        if (phase_ == Phase::Work) registerCatch(t);
    }
}

void Controller::tick(int64_t nowUs, const Sensors& s) { advance(nowUs, s); }

void Controller::onCatch(int64_t catchUs, const Sensors& s) {
    if (!active()) return;
    advance(catchUs, s);
    if (!active()) return;
    int64_t t = lastT_;
    totals_.strokes++;
    if (phase_ == Phase::LeadIn) {
        if (leadCatches_ >= program_.leadIn) {
            startEffort(t);
            registerCatch(t);
        } else {
            leadCatches_++;
        }
    } else if (phase_ == Phase::Work) {
        registerCatch(t);
    }
}

void Controller::cancel(int64_t nowUs) {
    if (!active()) return;
    advance(nowUs, last_);
    if (!active()) return;
    int64_t t = lastT_;
    if (phase_ == Phase::Work) endEffort(t, Status::Incomplete);
    finish(t, Outcome::Cancelled);
}

View Controller::view(int64_t nowUs) const {
    View v;
    v.phase = phase_;
    v.outcome = outcome_;
    v.efforts = count_;
    v.effort = phase_ == Phase::Idle ? -1 : idx_;
    v.lastResult = lastResult_;
    v.lastResultEndUs = lastResult_ >= 0 ? results_[lastResult_].endUs : 0;
    v.totals = totals_;
    if (phase_ == Phase::LeadIn) v.countdown = program_.leadIn - leadCatches_;
    if (active()) {
        v.gpsLost = !last_.gpsValid || nowUs - lastT_ > SENSOR_STALE_US;
        v.hrLost = !last_.hrValid || last_.hr == 0 || nowUs - lastT_ > SENSOR_STALE_US;
    }
    if (phase_ == Phase::Recovery) v.recoveryLeftS = maxd(0, (double)(recoveryEndUs_ - nowUs) * 1e-6);
    if (phase_ == Phase::Work) {
        const EffortResult& r = results_[idx_];
        v.effortSeconds = maxd(0, (double)(nowUs - live_.startUs) * 1e-6);
        v.effortMetres = live_.progressM;
        v.strokesStarted = live_.catches;
        v.strokesDone = live_.strokes;
        switch (r.type) {
            case LengthType::Metres: v.remaining = maxd(0, (double)r.length - live_.progressM); break;
            case LengthType::Strokes: v.remaining = maxd(0, (double)r.length - live_.strokes); break;
            default: v.remaining = maxd(0, (double)r.length - v.effortSeconds); break;
        }
        v.totals.workSeconds += v.effortSeconds;
        v.totals.workMetres += live_.progressM;
        v.totals.workStrokes += live_.strokes;
    }
    return v;
}

}  // namespace training
