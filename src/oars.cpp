#include "oars.h"

#include <Arduino.h>
#include <Preferences.h>
#include "nvs_backup.h"
#include <freertos/semphr.h>
#include <math.h>

#include <atomic>

#include "arc_alignment.h"
#include "board.h"
#include "boat_feedback.h"
#include "logger.h"
#include "oar_boats.h"
#include "oar_control.h"
#include "oar_protocol.h"
#include "oar_strokes.h"

#if SIM_MODE
#include "sim.h"
#endif

namespace oars {
namespace {

constexpr int AVG = 5;                   // strokes the averages run over
constexpr int OFFSET_BUCKETS = 32;       // one per second
constexpr int64_t OFFSET_WINDOW_S = 30;  // the clock offset is the best (lowest) of this many seconds
constexpr uint32_t WAIT_REF_MS = 2500;   // wait this long for the reference seat to report a stroke
constexpr uint32_t GROUP_WAIT_MS = 700;  // let the other seats report before the spread is taken
constexpr uint32_t PAIR_TIMEOUT_MS = 20000;
constexpr int PAIR_MIN_RSSI = -95;
constexpr uint32_t PAGE_WAIT_MS = 600;    // a version 2 stroke is taken without its blade page after this

struct Rec {
    bool used = false, resolved = false, paired = false;
    Side side = Side::Single;
    bool zeroed = false, autoZero = false;  // stick flags when received, not at delayed resolution
    uint8_t no = 0;
    int64_t catchUs = 0, finishUs = 0;  // stick clock until addStroke, then OpenRowCoach clock
    float catchDeg = 0, finishDeg = 0, recoveryS = 0;
    // The blade (version 2 sticks), NAN when unknown. See oartrack::Stroke.
    float featherDeg = NAN, featherS = NAN, driveTiltDeg = NAN, recoveryTiltDeg = NAN;
    // Keep the original integer timing. A round trip through float seconds
    // can move a measurement just outside the inclusive 10 ms cue threshold.
    int16_t squareMs = oarproto::NONE16;
    uint32_t seenMs = 0;
};

// A stroke of a version 2 stick while its pages come in.
struct Pending {
    int no = -1;
    uint8_t have = 0;  // a bit per page
    bool stale = false;
    uint32_t firstMs = 0;
    Rec r;
};

struct Hist {
    bool hasOff = false;
    float catchOff = 0, finishOff = 0, arc = 0, drive = 0, recovery = 0;
};

struct Sensor {
    // The stick's clock, unwrapped, and how it relates to ours.
    bool init = false;
    uint32_t last32 = 0;
    int64_t stickUs = 0;
    int64_t bucketMin[OFFSET_BUCKETS] = {};
    int64_t bucketSec[OFFSET_BUCKETS] = {};
    int64_t offsetUs = 0;  // our clock minus the stick's

    bool heard = false;
    uint32_t lastRecvMs = 0;
    uint32_t maxGapMs = 0;  // longest silence since the last status line (diagnostics)
    int rssi = 0;
    int battery = -1;
    bool zeroed = false, autoZero = false;
    float angle = 0;
    ArcCentre centre;
    int64_t learnAfterUs = 0;
    float feather = NAN, tilt = NAN;  // the blade now, version 2 sticks
    oarproto::Diagnostic diagnostic{};
    uint32_t diagnosticMs = 0, generation = 0;
    Pending pend;
    uint32_t pktCount = 0, rateStartMs = 0;
    float pps = 0;

    int strokeTotal = 0;
    int lastStrokeNo = -1;
    Rec ring[RING];
    int ringHead = 0;
};

struct Seat : StrokeHistory {
    Hist hist[AVG];
    int histHead = 0, histN = 0;
    bool hasLast = false, fallback = false;
    Hist last;
    float lastCatchDeg = 0, lastFinishDeg = 0;
};

SemaphoreHandle_t mutex = nullptr;
Fleet fleet;
SensorPool pool;
std::atomic<bool> watchingSaved{false};
Sensor sensors[MAX_SENSORS];
Seat seats[MAX_SEATS];
bool lineUp = true;
std::atomic<int> pairedCount{0};
std::atomic<uint32_t> lastPacket{0};
std::atomic<int> pairSeat{-1};
std::atomic<bool> identifying{false};
uint16_t candidate = 0;
Side pairSide = Side::Single;
uint32_t pairStartMs = 0;

float spreadC[AVG], spreadF[AVG];
int spreadHead = 0, spreadN = 0;

class Lock {
public:
    Lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(mutex); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

void resetClock(Sensor& s) {
    s.init = false;
    ++s.generation;
    s.diagnostic = {};
    s.centre = ArcCentre{};
    s.learnAfterUs = 0;
    s.offsetUs = 0;
    for (int i = 0; i < OFFSET_BUCKETS; i++) {
        s.bucketSec[i] = -1;
        s.bucketMin[i] = 0;
    }
    s.lastStrokeNo = -1;
    s.pend = Pending{};
    for (auto& r : s.ring) r = Rec{};
    s.ringHead = 0;
}

void resetSensor(int k) {
    sensors[k] = Sensor{};
    resetClock(sensors[k]);
}

void refreshRoster() {
    pool.refresh(fleet);
    int n = 0;
    for (const auto& s : fleet.current().slots)
        if (s.id) n++;
    pairedCount = n;
}

bool saveFleet(const Fleet& next, int seat = -1) {
    if (!next.valid()) return false;
#if !SIM_MODE
    Preferences prefs;
    if (!prefs.begin("oars", false)) return false;
    bool saved = prefs.putBytes("fleet2", &next, sizeof(next)) == sizeof(next);
    prefs.end();
    if (!saved) return false;
    nvs_backup::markDirty();
#endif
    bool changed = fleet.boat().layout() != next.boat().layout();
    if (!changed && seat < 0) {
        // A different distribution can change seat assignments on the same hull.
        for (int k = 0; k < MAX_SENSORS; ++k) {
            const auto& before = fleet.current().slots[k];
            const auto& after = next.current().slots[k];
            if (before.id != after.id || before.seat != after.seat || before.starboard != after.starboard)
                changed = true;
        }
    }
    for (int k = 0; k < MAX_SENSORS; ++k) {
        uint16_t id = next.current().slots[k].id;
        if (!changed && fleet.current().slots[k].id == id) continue;
        resetSensor(k);
        oarctl::assign(k, id);
    }
    fleet = next;
    if (changed) {
        for (auto& row : seats) row = Seat{};
        lastPacket = 0;
    } else if (seat >= 0) seats[seat] = Seat{};
    spreadHead = spreadN = 0;
    pairSeat = -1;
    refreshRoster();
    return true;
}

bool saveMapping(const Assignments& next, int seat) {
    Fleet updated = fleet;
    updated.replaceCurrent(next);
    return saveFleet(updated, seat);
}

bool online(const Sensor& s, uint32_t nowMs) { return s.heard && nowMs - s.lastRecvMs < ONLINE_MS; }

bool seatOnline(int seat, uint32_t nowMs) {
    const auto& mapping = fleet.current();
    for (int k = 0; k < MAX_SENSORS; ++k)
        if (mapping.slots[k].id && mapping.slots[k].seat == seat && online(sensors[k], nowMs)) return true;
    return false;
}

double tabS(const Sensor& s, int64_t stickUs) { return (double)(stickUs + s.offsetUs) * 1e-6; }

// The offset between the clocks: every packet gives "arrival minus stick clock", which is the true offset
// plus however long that packet took to get here. That is never negative, so the lowest value over the
// last half minute is the best estimate, and it follows the drift of the two crystals.
void noteOffsetSample(Sensor& s, int64_t recvUs) {
    int64_t sample = recvUs - s.stickUs;
    int64_t sec = recvUs / 1000000;
    int idx = (int)(sec % OFFSET_BUCKETS);
    if (s.bucketSec[idx] != sec) {
        s.bucketSec[idx] = sec;
        s.bucketMin[idx] = sample;
    } else if (sample < s.bucketMin[idx]) {
        s.bucketMin[idx] = sample;
    }
    bool have = false;
    int64_t best = 0;
    for (int i = 0; i < OFFSET_BUCKETS; i++) {
        if (s.bucketSec[i] < 0 || s.bucketSec[i] <= sec - OFFSET_WINDOW_S || s.bucketSec[i] > sec) continue;
        if (!have || s.bucketMin[i] < best) {
            best = s.bucketMin[i];
            have = true;
        }
    }
    if (have) s.offsetUs = best;
}

// The clock, signal and battery of a packet of either version. False for a packet already seen.
bool notePacket(Sensor& s, uint32_t ms, uint8_t battery, uint8_t flags, int16_t angleDeci, int rssi, int64_t recvUs) {
    uint32_t nowMs = (uint32_t)(recvUs / 1000);
    if (!s.init) {
        s.init = true;
        s.stickUs = (int64_t)ms * 1000;
        s.last32 = ms;
    } else {
        int32_t d = (int32_t)(ms - s.last32);
        if (d == 0) return false;  // the same packet again
        if (d < 0) {
            if (d > -3000) return false;  // out of order
            // The stick restarted: its clock began again.
            resetClock(s);
            s.init = true;
            s.stickUs = (int64_t)ms * 1000;
        } else {
            s.stickUs += (int64_t)d * 1000;
        }
        s.last32 = ms;
    }
    noteOffsetSample(s, recvUs);

    if (s.heard && s.lastRecvMs) {
        uint32_t gap = nowMs - s.lastRecvMs;
        if (gap > s.maxGapMs) s.maxGapMs = gap;
    }
    bool zeroed = (flags & oarproto::FLAG_ZEROED) != 0;
    bool automatic = zeroed && (flags & oarproto::FLAG_AUTO_ZERO) != 0;
    float angle = angleDeci * 0.1f;
    // A new stick zero invalidates both a learned and a hand-set display
    // offset. A half-turn correction can happen without a flag change.
    if (s.heard && (s.zeroed != zeroed || s.autoZero != automatic ||
                    (nowMs - s.lastRecvMs < 200 && fabsf(angle - s.angle) > 140))) {
        s.centre = ArcCentre{};
        s.learnAfterUs = s.stickUs;
    }
    s.heard = true;
    s.lastRecvMs = nowMs;
    lastPacket = nowMs;
    s.rssi = rssi;
    s.battery = battery <= 100 ? battery : -1;
    s.zeroed = zeroed;
    s.autoZero = automatic;
    s.angle = angle;
    s.pktCount++;
    if (!s.rateStartMs) s.rateStartMs = nowMs;
    if (nowMs - s.rateStartMs >= 2000) {
        float inst = s.pktCount * 1000.0f / (nowMs - s.rateStartMs);
        s.pps = s.pps > 0 ? 0.5f * s.pps + 0.5f * inst : inst;
        s.pktCount = 0;
        s.rateStartMs = nowMs;
    }
    return true;
}

const char* sideName(Side side) {
    return side == Side::Port ? "port" : side == Side::Starboard ? "starboard" : "single";
}

// Every packet's angles, on our clock: the oar's whole swing, not only its turning points.
void logLive(int k, const Sensor& s) {
    const auto& mapping = fleet.current();
    const auto& slot = mapping.slots[k];
    char f[12] = "", t[12] = "", line[80];
    if (!isnan(s.feather)) snprintf(f, sizeof(f), "%.1f", s.feather);
    if (!isnan(s.tilt)) snprintf(t, sizeof(t), "%.1f", s.tilt);
    snprintf(line, sizeof(line), "%.3f,%d,%.1f,%s,%s,%04X,%s,%d\n", tabS(s, s.stickUs), slot.seat + 1,
             s.angle, f, t, slot.id, sideName(mapping.side(k)), mapping.both(slot.seat));
    logger::write(logger::Stream::OarLive, line);
}

void addStroke(int k, const Rec& in, uint32_t nowMs) {
    Sensor& s = sensors[k];
    Rec& r = s.ring[s.ringHead];
    s.ringHead = (s.ringHead + 1) % RING;
    r = in;
    r.used = true;
    r.zeroed = s.zeroed;
    r.autoZero = s.autoZero;
    r.seenMs = nowMs;
    // Both protocol versions get here once per stroke. Pending pages can
    // still describe a stroke made before the user requested a fresh zero.
    if (r.catchUs >= s.learnAfterUs)
        s.centre.add(r.catchDeg, r.finishDeg, (float)(r.finishUs - r.catchUs) * 1e-6f);
    s.strokeTotal++;
    const auto& mapping = fleet.current();
    int seat = mapping.slots[k].seat;
    r.side = mapping.side(k);
    r.paired = mapping.both(seat);
    r.catchUs += s.offsetUs;
    r.finishUs += s.offsetUs;
    seats[seat].add({r.catchUs, r.finishUs, r.catchDeg, r.finishDeg, r.recoveryS}, r.side, r.paired, nowMs);
}

void ingest(int k, const oarproto::Packet& p, int rssi, int64_t recvUs) {
    Sensor& s = sensors[k];
    if (!notePacket(s, p.ms, p.battery, p.flags, p.angleDeci, rssi, recvUs)) return;
    s.feather = s.tilt = NAN;
    logLive(k, s);

    if (!(p.flags & oarproto::FLAG_STROKE) || p.catchAgoMs == oarproto::AGO_NONE ||
        p.finishAgoMs == oarproto::AGO_NONE)
        return;
    if (p.strokeNo == s.lastStrokeNo) return;
    bool first = s.lastStrokeNo < 0;
    s.lastStrokeNo = p.strokeNo;
    // The first packet of a stick repeats a stroke from before we were listening.
    if (first && p.catchAgoMs > 4000) return;

    Rec r;
    r.no = p.strokeNo;
    r.catchUs = s.stickUs - (int64_t)p.catchAgoMs * 1000;
    r.finishUs = s.stickUs - (int64_t)p.finishAgoMs * 1000;
    r.catchDeg = p.catchDeci * 0.1f;
    r.finishDeg = p.finishDeci * 0.1f;
    r.recoveryS = p.recoveryMs * 0.001f;
    addStroke(k, r, (uint32_t)(recvUs / 1000));
}

float deciOrNan(int16_t v) { return v == oarproto::NONE16 ? NAN : v * 0.1f; }
float msOrNan(int16_t v) { return v == oarproto::NONE16 ? NAN : v * 0.001f; }
float halfOrNan(int8_t v) { return v == oarproto::NONE8 ? NAN : v * 0.5f; }

// A version 2 stroke is used once its times and angles are in; the blade page is waited for a little.
void commitPending(int k, uint32_t nowMs) {
    Sensor& s = sensors[k];
    Pending& q = s.pend;
    if (q.no < 0 || (q.have & 3) != 3) return;
    s.lastStrokeNo = q.no;
    if (!q.stale) addStroke(k, q.r, nowMs);
    q = Pending{};
}

void ingest2(int k, const oarproto::Packet2& p, int rssi, int64_t recvUs) {
    Sensor& s = sensors[k];
    if (!notePacket(s, p.ms, p.battery, p.flags, p.angleDeci, rssi, recvUs)) return;
    bool blade = (p.flags & oarproto::FLAG_BLADE) != 0;
    s.feather = blade ? deciOrNan(p.featherDeci) : NAN;
    s.tilt = blade ? deciOrNan(p.tiltDeci) : NAN;
    logLive(k, s);

    if (!(p.flags & oarproto::FLAG_STROKE) || p.strokeNo == s.lastStrokeNo) return;
    uint32_t nowMs = (uint32_t)(recvUs / 1000);
    Pending& q = s.pend;
    if (q.no != p.strokeNo) {
        commitPending(k, nowMs);  // the one before, if its blade page never came
        q = Pending{};
        q.no = p.strokeNo;
        q.firstMs = nowMs;
        q.r.no = p.strokeNo;
    }
    int page = p.seq % oarproto::PAGES;
    switch (page) {
        case oarproto::PAGE_TIMES:
            if (p.times.catchAgoMs == oarproto::AGO_NONE || p.times.finishAgoMs == oarproto::AGO_NONE) return;
            q.r.catchUs = s.stickUs - (int64_t)p.times.catchAgoMs * 1000;
            q.r.finishUs = s.stickUs - (int64_t)p.times.finishAgoMs * 1000;
            q.r.recoveryS = p.times.recoveryMs * 0.001f;
            // The first stroke of a stick may be from before we were listening.
            q.stale = s.lastStrokeNo < 0 && p.times.catchAgoMs > 4000;
            break;
        case oarproto::PAGE_ANGLES:
            q.r.catchDeg = p.angles.catchDeci * 0.1f;
            q.r.finishDeg = p.angles.finishDeci * 0.1f;
            q.r.featherDeg = deciOrNan(p.angles.featherDeci);
            break;
        default:
            q.r.squareMs = p.blade.squareMs;
            q.r.featherS = msOrNan(p.blade.featherMs);
            q.r.driveTiltDeg = halfOrNan(p.blade.driveTiltHalf);
            q.r.recoveryTiltDeg = halfOrNan(p.blade.recoveryTiltHalf);
            break;
    }
    q.have |= (uint8_t)(1 << page);
    if (q.have == (1 << oarproto::PAGES) - 1) commitPending(k, nowMs);
}

// The seat the others are compared with: the highest numbered one that is online and rowing.
int refIndex(uint32_t nowMs) {
    for (int i = MAX_SEATS - 1; i >= 0; i--) {
        const Seat& s = seats[i];
        if (seatOnline(i, nowMs) && s.active(nowMs)) return i;
    }
    return -1;
}

void pushHist(Seat& s, const Hist& h) {
    s.hist[s.histHead] = h;
    s.histHead = (s.histHead + 1) % AVG;
    if (s.histN < AVG) s.histN++;
}

void logStroke(int k, const Sensor& s, const Rec& r, const Hist& h) {
    const auto& mapping = fleet.current();
    char id[5];
    oarproto::idText(mapping.slots[k].id, id);
    char offC[16] = "", offF[16] = "", rec[16] = "";
    if (h.hasOff) {
        snprintf(offC, sizeof(offC), "%.1f", h.catchOff);
        snprintf(offF, sizeof(offF), "%.1f", h.finishOff);
    }
    if (r.recoveryS > 0) snprintf(rec, sizeof(rec), "%.3f", r.recoveryS);
    char feather[12] = "", featherMs[12] = "", squareMs[12] = "", driveTilt[12] = "", recTilt[12] = "";
    if (!isnan(r.featherDeg)) snprintf(feather, sizeof(feather), "%.1f", r.featherDeg);
    if (!isnan(r.featherS)) snprintf(featherMs, sizeof(featherMs), "%.0f", r.featherS * 1000.0f);
    if (r.squareMs != oarproto::NONE16) snprintf(squareMs, sizeof(squareMs), "%d", r.squareMs);
    if (!isnan(r.driveTiltDeg)) snprintf(driveTilt, sizeof(driveTilt), "%.1f", r.driveTiltDeg);
    if (!isnan(r.recoveryTiltDeg)) snprintf(recTilt, sizeof(recTilt), "%.1f", r.recoveryTiltDeg);
    char line[240];
    snprintf(line, sizeof(line), "%.3f,%d,%s,%.3f,%.3f,%s,%s,%.1f,%.1f,%.1f,%.3f,%s,%d,%d,%s,%s,%s,%s,%s,%d,%d,%s,%d\n",
             board::nowS(), mapping.slots[k].seat + 1, id, r.catchUs * 1e-6, r.finishUs * 1e-6, offC, offF, r.catchDeg, r.finishDeg,
             r.catchDeg - r.finishDeg, h.drive, rec, s.rssi, s.battery, feather, featherMs, squareMs, driveTilt,
             recTilt, r.zeroed, r.autoZero, sideName(r.side), r.paired);
    logger::write(logger::Stream::Oars, line);
}

// Raw oars and logical seats use the same *seat* reference on the same clock.
template <typename T>
bool compare(const T& r, int ref, uint32_t nowMs, Hist& h) {
    h.arc = r.catchDeg - r.finishDeg;
    h.drive = (r.finishUs - r.catchUs) * 1e-6f;
    h.recovery = r.recoveryS;
    if (ref >= 0) {
        if (const auto* q = seats[ref].nearest(r.catchUs)) {
            h.hasOff = true;
            h.catchOff = (r.catchUs - q->catchUs) * 0.001f;
            h.finishOff = (r.finishUs - q->finishUs) * 0.001f;
            return true;
        }
        if (seats[ref].lastCatchUs >= r.catchUs + MATCH_US) return true;
    }
    return nowMs - r.seenMs >= WAIT_REF_MS;
}

void resolveStrokes(uint32_t nowMs, int ref) {
    for (int k = 0; k < MAX_SENSORS; ++k) {
        Sensor& s = sensors[k];
        for (Rec& r : s.ring) {
            Hist h;
            if (!r.used || r.resolved || !compare(r, ref, nowMs, h)) continue;
            r.resolved = true;
            logStroke(k, s, r, h);
        }
    }
    for (Seat& s : seats) {
        for (SeatStroke& r : s.ring) {
            Hist h;
            if (!r.used || r.waiting || r.resolved || !compare(r, ref, nowMs, h)) continue;
            r.resolved = true;
            pushHist(s, h);
            s.hasLast = true;
            s.fallback = r.fallback;
            s.last = h;
            s.lastCatchDeg = r.catchDeg;
            s.lastFinishDeg = r.finishDeg;
        }
    }
}

// How far apart the seats were at one stroke of the reference seat, once the others have had time to report.
void takeSpread(uint32_t nowMs, int ref) {
    if (ref < 0) return;
    Seat& rs = seats[ref];
    for (SeatStroke& r : rs.ring) {
        if (!r.used || r.waiting || r.groupDone || nowMs - r.seenMs < GROUP_WAIT_MS) continue;
        bool waiting = false;
        for (const Seat& s : seats)
            for (const auto& q : s.ring)
                if (q.waiting && llabs(q.catchUs - r.catchUs) < MATCH_US) waiting = true;
        if (waiting) continue;
        r.groupDone = true;
        int64_t minC = r.catchUs, maxC = minC;
        int64_t minF = r.finishUs, maxF = minF;
        int n = 1;
        for (int k = 0; k < MAX_SEATS; k++) {
            if (k == ref || !seatOnline(k, nowMs)) continue;
            const auto* q = seats[k].nearest(r.catchUs);
            if (!q) continue;
            if (q->catchUs < minC) minC = q->catchUs;
            if (q->catchUs > maxC) maxC = q->catchUs;
            if (q->finishUs < minF) minF = q->finishUs;
            if (q->finishUs > maxF) maxF = q->finishUs;
            n++;
        }
        if (n < 2) continue;
        spreadC[spreadHead] = (maxC - minC) * 0.001f;
        spreadF[spreadHead] = (maxF - minF) * 0.001f;
        spreadHead = (spreadHead + 1) % AVG;
        if (spreadN < AVG) spreadN++;
    }
}

#if SIM_MODE
// Paired quad: starboard catches 40 ms later. Periodically lose seat 1's starboard sensor.
// Each has its own clock, started at a different value, so the clock matching is exercised too.
constexpr float SIM_OFFSET_MS[MAX_SEATS] = {35, -20, 60, 0, 15, 30, -25, 0};
constexpr float SIM_DRIVE_FRAC = 0.38f;

struct SimSeat {
    float lastPhase = -1;
    bool haveCatch = false, announced = true;
    double catchT = 0, finishT = 0, prevFinishT = -1, recovery = 0;
    uint8_t strokeNo = 0, seq = 0;
};
SimSeat simSeats[MAX_SENSORS];
uint32_t simLastMs = 0;

float simJitterS() { return ((rand() / (float)RAND_MAX) * 2.0f - 1.0f) * 0.008f; }

void simTick(uint32_t nowMs) {
    const auto& mapping = fleet.current();
    if (nowMs - simLastMs < 50) return;
    simLastMs = nowMs;
    double t = board::nowS();
    for (int k = 0; k < MAX_SENSORS; k++) {
        const auto& slot = mapping.slots[k];
        if (!slot.id) continue;
        SimSeat& q = simSeats[k];
        double off = (SIM_OFFSET_MS[slot.seat] + (slot.starboard ? 40 : 0)) * 1e-3;
        double ts = t - off;
        float ph = sim::strokePhase(ts);
        float period = 60.0f / sim::rateSpm(ts);
        if (q.lastPhase >= 0 && ph < q.lastPhase - 0.5f) {
            q.catchT = ts - ph * period + off;
            q.haveCatch = true;
            q.announced = false;
        }
        q.lastPhase = ph;
        if (q.haveCatch && !q.announced && ph >= SIM_DRIVE_FRAC && ph < 0.9f) {
            q.announced = true;
            q.strokeNo++;
            q.finishT = q.catchT + SIM_DRIVE_FRAC * period + simJitterS();
            q.recovery = q.prevFinishT > 0 ? q.catchT - q.prevFinishT : 0;
            q.prevFinishT = q.finishT;
        }
        float catchDeg = 52.0f + 2.0f * k, finishDeg = -34.0f - 1.0f * k;
        float a;
        if (ph < SIM_DRIVE_FRAC) a = finishDeg + (catchDeg - finishDeg) * 0.5f * (1.0f + cosf((float)M_PI * ph / SIM_DRIVE_FRAC));
        else a = catchDeg + (finishDeg - catchDeg) * 0.5f * (1.0f + cosf((float)M_PI * (ph - SIM_DRIVE_FRAC) / (1.0f - SIM_DRIVE_FRAC)));

        // The blade: square and low in the drive, flat and up in the recovery, square again a little early.
        float rec = (ph - SIM_DRIVE_FRAC) / (1.0f - SIM_DRIVE_FRAC);
        float feather = ph < SIM_DRIVE_FRAC ? 0.0f
                        : rec < 0.1f        ? 900.0f * rec
                        : rec < 0.8f        ? 90.0f
                                            : fmaxf(0.0f, 900.0f * (0.9f - rec));
        float tilt = ph < SIM_DRIVE_FRAC ? -8.0f + 0.5f * k : -1.0f;

        oarproto::Packet2 p{};
        p.magic = oarproto::MAGIC;
        p.version = oarproto::VERSION_2;
        p.id = slot.id;
        p.seq = q.seq++;
        p.ms = (uint32_t)(t * 1000.0) + 50000u * (uint32_t)(k + 1);
        p.battery = (uint8_t)(85 - 7 * k);
        p.angleDeci = (int16_t)lroundf(a * 10.0f);
        p.featherDeci = (int16_t)lroundf(feather * 10.0f);
        p.tiltDeci = (int16_t)lroundf(tilt * 10.0f);
        p.flags = oarproto::FLAG_ZEROED | oarproto::FLAG_BLADE;
        if (q.strokeNo > 0) {
            p.flags |= oarproto::FLAG_STROKE;
            p.strokeNo = q.strokeNo;
            switch (p.seq % oarproto::PAGES) {
                case oarproto::PAGE_TIMES:
                    p.times.catchAgoMs = (uint16_t)fmin(65000.0, (t - q.catchT) * 1000.0);
                    p.times.finishAgoMs = (uint16_t)fmin(65000.0, (t - q.finishT) * 1000.0);
                    p.times.recoveryMs = q.recovery > 0 ? (uint16_t)(q.recovery * 1000.0) : 0;
                    break;
                case oarproto::PAGE_ANGLES:
                    p.angles.catchDeci = (int16_t)lroundf(catchDeg * 10.0f);
                    p.angles.finishDeci = (int16_t)lroundf(finishDeg * 10.0f);
                    p.angles.featherDeci = (int16_t)(880 + 10 * k);
                    break;
                default:
                    p.blade.squareMs = (int16_t)(300 - 50 * k);
                    p.blade.featherMs = 90;
                    p.blade.driveTiltHalf = (int8_t)(-16 + k);
                    p.blade.recoveryTiltHalf = -2;
                    break;
            }
        }
        if (slot.seat == 0 && slot.starboard && nowMs % 60000 >= 48000) continue;
        ingest2(k, p, -55 - 3 * k, board::nowUs());
        auto& d = sensors[k].diagnostic;
        d.id = p.id;
        d.ms = p.ms;
        d.flags = oarproto::DIAG_AXIS | (ph < SIM_DRIVE_FRAC ? oarproto::DIAG_DRIVE : oarproto::DIAG_RECOVERY);
        d.shaft[0] = 127;
        float el = tilt * 0.017453293f, roll = (90 - feather) * 0.017453293f;
        d.up[0] = lroundf(16384 * sinf(el));
        d.up[1] = lroundf(16384 * cosf(el) * sinf(roll));
        d.up[2] = lroundf(16384 * cosf(el) * cosf(roll));
        for (int i = 0; i < 3; ++i) d.raw[i] = d.up[i] / 8;
        sensors[k].diagnosticMs = nowMs;
    }
}
#endif

}  // namespace

void begin() {
    mutex = xSemaphoreCreateMutex();
    for (int k = 0; k < MAX_SENSORS; ++k) resetSensor(k);
    Assignments mapping;
#if SIM_MODE
    for (int i = 0; i < 4; ++i) {
        mapping.setMode(i, Side::Port);
        mapping.assign(i, Side::Port, 0x5100 + i * 2);
        mapping.assign(i, Side::Starboard, 0x5101 + i * 2);
    }
    Serial.println("[oars] simulation: paired quad");
    fleet.importLegacy(mapping);
#else
    Preferences prefs;
    prefs.begin("oars", true);
    bool loaded = prefs.getBytesLength("fleet2") == sizeof(fleet) &&
                  prefs.getBytes("fleet2", &fleet, sizeof(fleet)) == sizeof(fleet) && fleet.valid();
    if (!loaded && prefs.getBytesLength("fleet1") == sizeof(FleetV1)) {
        FleetV1 previous;
        loaded = prefs.getBytes("fleet1", &previous, sizeof(previous)) == sizeof(previous) && previous.valid();
        if (loaded) fleet.importV1(previous);
    }
    if (!loaded) {
        fleet = Fleet{};
        if (prefs.getBytesLength("slots1")) {
            if (prefs.getBytes("slots1", &mapping, sizeof(mapping)) != sizeof(mapping) || !mapping.valid()) {
                mapping = Assignments{};
                Serial.println("[oars] invalid sensor assignments");
            }
        } else {
            for (int i = 0; i < MAX_SEATS; ++i) {
                char key[4];
                snprintf(key, sizeof(key), "s%d", i);
                mapping.assign(i, Side::Single, prefs.getUShort(key, 0));
            }
        }
        fleet.importLegacy(mapping);
    }
    prefs.end();
#endif
    for (int k = 0; k < MAX_SENSORS; ++k) oarctl::assign(k, fleet.current().slots[k].id);
    refreshRoster();
}

void update() {
    Lock lock;
    uint32_t nowMs = millis();
    int ps = pairSeat.load();
    if (ps >= 0 && nowMs - pairStartMs > PAIR_TIMEOUT_MS) {
        pairSeat = -1;
        Serial.println("[oars] no stick pressed, pairing ended");
    }
#if SIM_MODE
    simTick(nowMs);
#endif
    for (int k = 0; k < MAX_SENSORS; ++k) {
        const Pending& p = sensors[k].pend;
        if (p.no >= 0 && nowMs - p.firstMs >= PAGE_WAIT_MS) commitPending(k, nowMs);
    }
    for (auto& seat : seats) seat.expire(nowMs);
    int ref = refIndex(nowMs);
    resolveStrokes(nowMs, ref);
    takeSpread(nowMs, ref);
}

CatchTiming catchTiming(int64_t hullUs) {
    Lock lock;
    CatchTiming out;
    float offsets[MAX_SENSORS], square[MAX_SENSORS];
    int paired = 0, n = 0, ns = 0;
    const auto& mapping = fleet.current();
    uint32_t now = millis();
    out.roster = fleet.selected + 1;
    for (int k = 0; k < MAX_SENSORS; ++k) {
        const auto& slot = mapping.slots[k];
        if (!slot.id) continue;
        out.roster = (out.roster * 16777619u) ^ (slot.id * 16u + slot.seat * 2 + slot.starboard);
        ++paired;
        if (!online(sensors[k], now)) continue;
        const Rec* match = nullptr;
        for (const auto& r : sensors[k].ring) {
            if (!r.used || llabs(r.catchUs - hullUs) >= 350000) continue;
            if (match) return out; // ambiguous
            match = &r;
        }
        if (!match) continue;
        offsets[n++] = (float)(match->catchUs - hullUs);
        int ms = match->squareMs;
        if (ms >= -300 && ms <= 1000 && ms < lroundf(match->recoveryS * 1000)) square[ns++] = ms;
    }
    int need = paired == 8 ? 7 : paired;
    if (need && n >= need) out.reversalUs = hullUs + (int64_t)feedback::median(offsets, n);
    if (need && ns >= need) out.squareMs = feedback::median(square, ns);
    return out;
}

View view(const BoatPlan* preview) {
    View v;
    Lock lock;
    const auto& shown = preview ? preview->fleet : fleet;
    const auto& mapping = shown.current();
    v.boat = shown.selected;
    v.mirrored = shown.mirrored();
    v.custom = !shown.boat().fits(mapping);
    v.hasKnownSensors = pool.count != 0;
    for (const auto& slot : fleet.layouts[0].slots)
        if (slot.id) v.hasCustom = true;
    uint32_t nowMs = millis();
    v.lineUp = lineUp;
    CrewCentre crew;
    for (const Sensor& s : sensors) crew.include(s.centre, online(s, nowMs));
    v.ref = preview ? -1 : refIndex(nowMs);
    v.pairingSeat = pairSeat.load();
    v.pairingSide = pairSide;
    for (int k = 0; k < MAX_SENSORS; k++) {
        const auto& slot = mapping.slots[k];
        if (!slot.id) continue;
        const Sensor& s = sensors[k];
        SeatView& row = v.seat[slot.seat];
        SensorView& o = !mapping.sculling[slot.seat] ? static_cast<SensorView&>(row)
                                                     : slot.starboard ? row.starboard : row.port;
        o.paired = true;
        v.sensors++;
        o.id = slot.id;
        oarproto::idText(slot.id, o.idText);
        pool.describe(slot.id, o, nowMs);
        if (preview) {
            if (o.online) ++v.sensorsOnline;
            continue;
        }
        o.online = online(s, nowMs);
        if (o.online) v.sensorsOnline++;
        o.ageMs = s.heard ? nowMs - s.lastRecvMs : 0xFFFFFFFF;
        o.rssi = s.rssi;
        o.battery = s.battery;
        o.zeroed = s.zeroed;
        o.autoZero = s.autoZero;
        o.angleDeg = s.angle;
        if (o.online) o.featherDeg = s.feather;
        o.localZero = s.centre.manual;
        o.aligned = s.centre.ready();
        o.fanDeg = s.angle + (lineUp ? crew.shift(s.centre) : 0);
        o.packetsPerS = o.online ? s.pps : 0;
        o.strokes = s.strokeTotal;
    }
    for (int k = 0; k < MAX_SEATS; ++k) {
        const Seat& s = seats[k];
        SeatView& o = v.seat[k];
        o.sculling = mapping.sculling[k];
        if (o.sculling) {
            static_cast<SensorView&>(o) = o.port.online || !o.starboard.paired ? o.port : o.starboard;
            o.featherDeg = NAN;  // Roll belongs to a physical oar, never the combined seat.
            if (o.port.online && o.starboard.online) {
                o.angleDeg = (o.port.angleDeg + o.starboard.angleDeg) / 2;
                o.fanDeg = (o.port.fanDeg + o.starboard.fanDeg) / 2;
            }
        }
        if (!o.paired) continue;
        ++v.paired;
        if (o.online) ++v.online;
        if (preview) continue;
        o.strokes = s.strokeTotal;
        o.fallback = s.fallback;
        if (s.hasLast) {
            o.hasStroke = true;
            o.catchDeg = s.lastCatchDeg;
            o.finishDeg = s.lastFinishDeg;
            o.arcDeg = s.last.arc;
            o.driveS = s.last.drive;
            o.recoveryS = s.last.recovery;
            o.hasOffset = s.last.hasOff;
            o.catchOffsetMs = s.last.catchOff;
            o.finishOffsetMs = s.last.finishOff;
        }
        if (s.histN) {
            int offN = 0;
            float c = 0, f = 0, arc = 0, drive = 0, rec = 0;
            int recN = 0;
            for (int i = 0; i < s.histN; i++) {
                const Hist& h = s.hist[i];
                arc += h.arc;
                drive += h.drive;
                if (h.recovery > 0) {
                    rec += h.recovery;
                    recN++;
                }
                if (h.hasOff) {
                    c += h.catchOff;
                    f += h.finishOff;
                    offN++;
                }
            }
            o.avgN = s.histN;
            o.avgArcDeg = arc / s.histN;
            o.avgDriveS = drive / s.histN;
            o.avgRecoveryS = recN ? rec / recN : 0;
            if (offN) {
                o.avgHasOffset = true;
                o.avgCatchOffsetMs = c / offN;
                o.avgFinishOffsetMs = f / offN;
            }
        }
    }
    if (spreadN) {
        float c = 0, f = 0;
        for (int i = 0; i < spreadN; i++) {
            c += spreadC[i];
            f += spreadF[i];
        }
        v.hasSpread = true;
        v.catchSpreadMs = c / spreadN;
        v.finishSpreadMs = f / spreadN;
    }
    return v;
}

Probe probe(int seat, Side side) {
    Lock lock;
    const auto& mapping = fleet.current();
    Probe out;
    int k = mapping.index(seat, side);
    if (k < 0) return out;
    const Sensor& s = sensors[k];
    uint32_t now = millis();
    out.id = mapping.slots[k].id;
    out.generation = s.generation;
    if (s.heard) out.ageMs = now - s.lastRecvMs;
    out.stickMs = s.last32;
    out.battery = s.battery;
    out.rssi = s.rssi;
    out.zeroed = s.zeroed;
    out.sweep = s.angle;
    out.feather = s.feather;
    out.tilt = s.tilt;
    const Rec& last = s.ring[(s.ringHead + RING - 1) % RING];
    out.catchUs = last.catchUs;
    out.finishUs = last.finishUs;
    out.packet = s.diagnostic;
    if (out.packet.id) out.diagnosticAgeMs = now - s.diagnosticMs;
    return out;
}

void toggleLineUp() {
    Lock lock;
    lineUp = !lineUp;
}

bool calibrateFan(int seat, bool manual, Side side) {
    Lock lock;
    int k = fleet.current().index(seat, side);
    if (k < 0) return false;
    Sensor& s = sensors[k];
    uint32_t now = millis();
    if (!online(s, now) || (manual && now - s.lastRecvMs > 300)) return false;
    s.centre = ArcCentre{};
    s.learnAfterUs = s.stickUs;
    if (manual) s.centre.zeroHere(s.angle);
    lineUp = true;
    return true;
}

bool planBoat(int index, Distribution mode, BoatPlan& plan) {
    Lock lock;
    return plan.prepare(fleet, pool, index, mode, millis());
}

int selectBoat(int index, bool flip, const BoatPlan* plan) {
    Lock lock;
    if (identifying || pairSeat >= 0 || oarctl::busy()) return -1;
    if (plan) {
        if (flip || plan->fleet.selected != index) return -1;
        return saveFleet(plan->fleet) ? plan->reused : -1;
    }
    Fleet next = fleet;
    if (!next.select(index, flip)) return -1;
    return saveFleet(next) ? 0 : -1;
}

void watchSavedSensors(bool enabled) {
    Lock lock;
    watchingSaved = enabled && pool.count > 0;
}

bool setMode(int seat, Side existingSide) {
    if (oarctl::busy()) return false;
    Lock lock;
    Assignments next = fleet.current();
    return next.setMode(seat, existingSide) && saveMapping(next, seat);
}

bool startPairing(int seat, Side side) {
    if (oarctl::busy()) return false;
    Lock lock;
    const auto& mapping = fleet.current();
    if (identifying || !mapping.canAssign(seat, side)) return false;
    pairStartMs = millis();
    pairSide = side;
    pairSeat = seat;
#if SIM_MODE
    Assignments next = mapping;
    return next.assign(seat, side, 0x5200 + next.find(0)) >= 0 && saveMapping(next, seat);
#else
    Serial.printf("[oars] press the button of the stick for seat %d\n", seat + 1);
    return true;
#endif
}

void cancelPairing() {
    Lock lock;
    pairSeat = -1;
}

void identify() {
    Lock lock;
    candidate = 0;
    identifying = pairSeat < 0 && !oarctl::busy();
#if SIM_MODE
    const auto& mapping = fleet.current();
    if (identifying && mapping.find(0) >= 0) candidate = 0x5200 + mapping.find(0);
#endif
}

uint16_t identified() {
    Lock lock;
    return candidate;
}

void cancelIdentify() {
    Lock lock;
    identifying = false;
    candidate = 0;
}

bool saveIdentified(int seat, Side side, uint16_t id) {
    Lock lock;
    if (!identifying || !id || id != candidate || oarctl::busy()) return false;
    if (fleet.selected && !fleet.boat().accepts(seat, side)) return false;
    Assignments next = fleet.current();
    if (!next.addOar(seat, side, id) || !saveMapping(next, seat)) return false;
    identifying = false;
    candidate = 0;
    return true;
}

bool forget(int seat, Side side) {
    if (oarctl::busy()) return false;
    Lock lock;
    const auto& mapping = fleet.current();
    int k = mapping.index(seat, side);
    if (k < 0) return false;
    Assignments next = mapping;
    next.slots[k] = {};
    return saveMapping(next, seat);
}

bool hasSaved() { return pairedCount.load() > 0; }
uint32_t lastPacketMs() { return lastPacket; }
bool wantsScan() { return pairedCount.load() > 0 || pairSeat.load() >= 0 || identifying || watchingSaved; }
int pairingSeat() { return pairSeat.load(); }

size_t describe(char* out, size_t n) {
    if (!n) return 0;
    Lock lock;
    const auto& mapping = fleet.current();
    size_t w = 0;
    out[0] = 0;
    for (int k = 0; k < MAX_SENSORS && w + 1 < n; k++) {
        const auto& slot = mapping.slots[k];
        if (!slot.id) continue;
        Sensor& s = sensors[k];
        const char* side = mapping.side(k) == Side::Single ? "" : slot.starboard ? "S" : "P";
        w += snprintf(out + w, n - w, "%s%d%s:%04X %s %d dBm %.1f/s gap %lu ms", w ? ", " : "",
                      slot.seat + 1, side, slot.id, online(s, millis()) ? "on" : "off", s.rssi, s.pps,
                      (unsigned long)s.maxGapMs);
        s.maxGapMs = 0;
    }
    return w;
}

void onAdvert(const uint8_t* addr, uint8_t addrType, int rssi, const uint8_t* payload, size_t len) {
    if (!mutex) return;
    oarproto::Packet p;
    oarproto::Packet2 p2;
    bool v2 = oarproto::parse(payload, len, p2);
    if (!v2 && !oarproto::parse(payload, len, p)) {
        oarproto::Diagnostic d;
        if (!oarproto::parse(payload, len, d) || !d.id) return;
        Lock lock;
        int k = fleet.current().find(d.id);
        if (k < 0) return;
        Sensor& s = sensors[k];
        // Never advance the stroke clock or refresh a stale v2 stream.
        if (!s.init || abs((int32_t)(d.ms - s.last32)) > 1500 ||
            (s.diagnostic.id && (int32_t)(d.ms - s.diagnostic.ms) <= 0)) return;
        s.diagnostic = d;
        s.diagnosticMs = millis();
        return;
    }
    uint16_t id = v2 ? p2.id : p.id;
    uint8_t flags = v2 ? p2.flags : p.flags;
    int64_t recvUs = board::nowUs();

    if (!id) return;
    Lock lock;
    // Observe only previously saved IDs. Only the selected boat feeds the
    // stroke tracker, control state and recordings below.
    pool.observe(id, uint32_t(recvUs / 1000));
    const auto& mapping = fleet.current();
    int ps = pairSeat.load();
    int k = mapping.find(id);
    bool pressed = (flags & oarproto::FLAG_BUTTON) && rssi > PAIR_MIN_RSSI;
    if (identifying && !candidate && pressed) candidate = id;
    if (k < 0 && ps >= 0 && pressed) {
        Assignments next = mapping;
        if (next.assign(ps, pairSide, id) >= 0 && saveMapping(next, ps))
            Serial.printf("[oars] seat %d is stick %04X (rssi %d)\n", ps + 1, id, rssi);
    } else if (k >= 0) {
        oarctl::observe(k, addr, addrType, v2 && (flags & oarproto::FLAG_CONTROL));
        if (v2) ingest2(k, p2, rssi, recvUs);
        else ingest(k, p, rssi, recvUs);
    }
}

#ifdef OPENROWCOACH_DEMO
void demoCrew(const Assignments& crew) {
    Lock lock;
    Fleet next;
    next.importLegacy(crew);  // also picks the boat: eight sculls on four seats are a quad
    saveFleet(next);
}

void demoShow(uint16_t id, float angleDeg, float featherDeg) {
    Lock lock;
    int k = fleet.current().find(id);
    if (k < 0 || !online(sensors[k], millis())) return;
    sensors[k].angle = angleDeg;
    sensors[k].feather = featherDeg;
}

void demoIngest2(uint16_t id, const oarproto::Packet2& p, int rssi, int64_t recvUs) {
    Lock lock;
    int k = fleet.current().find(id);
    if (k >= 0) ingest2(k, p, rssi, recvUs);
}
#endif

}  // namespace oars
