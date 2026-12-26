#include "training_session.h"

#include <stdio.h>

namespace training {

namespace {

const char* metricName(Metric m) {
    switch (m) {
        case Metric::Split500: return "split500";
        case Metric::Rate: return "rate";
        case Metric::MetresPerStroke: return "mps";
        case Metric::HeartRate: return "hr";
        default: return "none";
    }
}

const char* lengthUnit(LengthType t) {
    switch (t) {
        case LengthType::Metres: return "m";
        case LengthType::Strokes: return "strokes";
        case LengthType::Seconds: return "s";
        default: return "";
    }
}

}  // namespace

ArmResult Session::arm(const Program& program) {
    ArmResult r;
    if (ctl_.active() || p_.recording()) {
        r.refusal = Refusal::Busy;
        return r;
    }
    int64_t now = p_.nowUs();
    Err e = ctl_.arm(program, now, p_.sensors());
    if (e != Err::Ok) {
        r.err = e;
        r.refusal = Refusal::Invalid;
        return r;
    }
    head_ = queued_ = 0;
    armUs_ = now;
    own_ = true;
    bool started = p_.startRecording();
    own_ = false;
    if (!started) {
        ctl_.reset();
        r.refusal = Refusal::Blocked;
        return r;
    }

    p_.note("kind", "training");
    p_.note("training_program", program.name);
    char value[40];
    snprintf(value, sizeof(value), "%d", program.leadIn);
    p_.note("training_lead_in_strokes", value);
    snprintf(value, sizeof(value), "%d", ctl_.effortCount());
    p_.note("training_efforts", value);
    lapPhase_ = ctl_.phase();
    lapEffort_ = ctl_.currentEffort();
    noteLap();
    return r;
}

void Session::dismiss() {
    if (ctl_.active()) return;
    ctl_.reset();
    head_ = queued_ = 0;
}

void Session::onCatch(int64_t catchUs) {
    // A catch from before the Arm tap is not a lead-in stroke.
    if (!ctl_.active() || stopping_ || catchUs < armUs_) return;
    if (queued_ == QUEUE) {
        // Only when update() has not run for many strokes: keep the order, skip the laps.
        const Catch& old = queue_[head_];
        ctl_.onCatch(old.us, old.s);
        head_ = (head_ + 1) % QUEUE;
        queued_--;
    }
    Catch& c = queue_[(head_ + queued_) % QUEUE];
    c.us = catchUs;
    c.s = p_.sensors();
    queued_++;
}

void Session::drain() {
    while (queued_ > 0 && !ctl_.done()) {
        Catch c = queue_[head_];
        head_ = (head_ + 1) % QUEUE;
        queued_--;
        ctl_.onCatch(c.us, c.s);
        syncLaps();
    }
    if (ctl_.done()) head_ = queued_ = 0;
}

void Session::advance(int64_t now) {
    drain();
    if (ctl_.done()) return;
    ctl_.tick(now, p_.sensors());
    syncLaps();
}

void Session::syncLaps() {
    if (!ctl_.active()) return;  // the final lap is closed by the stop
    Phase ph = ctl_.phase();
    int effort = ctl_.currentEffort();
    if (ph == lapPhase_ && effort == lapEffort_) return;
    own_ = true;
    p_.lap();
    own_ = false;
    lapPhase_ = ph;
    lapEffort_ = effort;
    noteLap();
}

void Session::noteLap() {
    char key[32], value[128];
    int lap = p_.lapNumber();
    int n = ctl_.effortCount();
    int e = ctl_.currentEffort();
    snprintf(key, sizeof(key), "training_lap_%d", lap);
    switch (ctl_.phase()) {
        case Phase::LeadIn:
            snprintf(value, sizeof(value), "leadin;strokes=%d", ctl_.leadIn());
            p_.note(key, value);
            return;
        case Phase::Recovery: {
            const PlannedEffort* after = ctl_.planned(e - 1);
            snprintf(value, sizeof(value), "recovery;after=%d/%d;seconds=%d", e, n, after ? after->recoveryS : 0);
            p_.note(key, value);
            return;
        }
        case Phase::Work: {
            const PlannedEffort* pl = ctl_.planned(e);
            const Exercise* ex = ctl_.exercise(e);
            if (!pl || !ex) return;
            snprintf(value, sizeof(value), "work;effort=%d/%d;repeat=%d/%d;group=%d/%d;length=%lu%s;exercise=%s", e + 1,
                     n, pl->repeat, pl->repeats, pl->groupRepeat, pl->groupRepeats, (unsigned long)ex->length,
                     lengthUnit(ex->type), ex->name);
            p_.note(key, value);
            snprintf(key, sizeof(key), "training_goal_%d", lap);
            // Ranges in the library's units: tenths for split, rate and metres per stroke, bpm for heart rate.
            if (ex->secondary.metric != Metric::None) {
                snprintf(value, sizeof(value), "primary=%s:%d-%d;secondary=%s:%d-%d", metricName(ex->primary.metric),
                         ex->primary.lo, ex->primary.hi, metricName(ex->secondary.metric), ex->secondary.lo,
                         ex->secondary.hi);
            } else {
                snprintf(value, sizeof(value), "primary=%s:%d-%d", metricName(ex->primary.metric), ex->primary.lo,
                         ex->primary.hi);
            }
            p_.note(key, value);
            return;
        }
        default: return;
    }
}

void Session::conclude() {
    char value[40];
    p_.note("training_outcome", ctl_.outcome() == Outcome::Completed ? "completed" : "cancelled");
    snprintf(value, sizeof(value), "%d/%d", ctl_.scoredEfforts(), ctl_.effortCount());
    p_.note("training_efforts_complete", value);
}

void Session::end(int64_t now) {
    advance(now);
    if (!ctl_.done()) ctl_.cancel(now);
    conclude();
}

void Session::update() {
    if (!ctl_.active() || stopping_) return;
    int64_t now = p_.nowUs();
    if (!p_.recording()) {
        // The recording went away without passing through beforeStop().
        end(now);
        return;
    }
    advance(now);
    if (!ctl_.done()) return;
    conclude();
    stopping_ = true;
    p_.stopRecording();
    stopping_ = false;
}

void Session::cancel() {
    if (!ctl_.active() || stopping_) return;
    end(p_.nowUs());
    stopping_ = true;
    p_.stopRecording();
    stopping_ = false;
}

void Session::beforeStop(int64_t nowUs) {
    if (!ctl_.active() || stopping_) return;
    end(nowUs);
}

}  // namespace training
