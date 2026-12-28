// The demo's sensors. A recording (the files the tablet writes to its SD card) is played through the
// firmware's own code: IMU samples into imu::step(), GPS fixes into the code that handles a receiver's fixes,
// heart rate into the demo's hr stand-in, and the oar sticks' packets into oars::ingest2(). Nothing here
// draws or decides anything; the strokes, the rate, the distance and the oar comparison are the firmware's.
//
// The recording is one minute. It plays on a loop: the boat jumps back to where it started, which adds no
// distance, while the clock, the training and the distance since the start of it keep going.
#include "replay.h"

#include <emscripten.h>
#include <cmath>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <string>
#include <vector>

#include "board.h"
#include "demo_clock.h"
#include "gps_nav.h"
#include "hr.h"
#include "imu_stroke.h"
#include "metrics.h"
#include "oar_assignments.h"
#include "oar_protocol.h"
#include "oars.h"
#include "settings.h"
#include "startup_ui.h"
#include "training_session.h"

namespace {

constexpr int FORMAT = 1;
constexpr uint64_t TICK_US = 10000;  // the firmware loop runs every 10 ms, which is also the IMU rate
constexpr double TICK_S = 0.01;
constexpr int SEATS = oars::MAX_SEATS;
constexpr int OARS = SEATS * 3;  // every place a stick can have: a seat's single oar, port or starboard
constexpr int oarIndex(int seat, oars::Side side) { return seat * 3 + (int)side; }
constexpr float PI_F = 3.14159265f;

// ---- reading the files -----------------------------------------------------------------------------

// A CSV text split in place: every field is a pointer into one copy of the text.
struct Csv {
    std::string buf;
    std::vector<std::string> head;
    std::vector<std::vector<const char*>> rows;

    bool parse(const char* text) {
        if (!text) return false;
        buf = text;
        size_t i = 0, n = buf.size();
        bool first = true;
        while (i < n) {
            size_t e = buf.find('\n', i);
            if (e == std::string::npos) e = n;
            size_t end = e;
            if (end > i && buf[end - 1] == '\r') end--;
            if (end > i) {
                std::vector<const char*> f;
                size_t s = i;
                for (size_t k = i; k <= end; k++) {
                    if (k == end || buf[k] == ',') {
                        buf[k] = '\0';
                        f.push_back(&buf[s]);
                        s = k + 1;
                    }
                }
                if (first) {
                    for (const char* h : f) head.push_back(h);
                    first = false;
                } else {
                    rows.push_back(std::move(f));
                }
            }
            i = e + 1;
        }
        return !head.empty();
    }
    int col(const char* name) const {
        for (size_t i = 0; i < head.size(); i++)
            if (head[i] == name) return (int)i;
        return -1;
    }
    static double num(const std::vector<const char*>& r, int c) {
        if (c < 0 || c >= (int)r.size() || !r[c][0]) return NAN;
        return strtod(r[c], nullptr);
    }
    static const char* str(const std::vector<const char*>& r, int c) {
        return c < 0 || c >= (int)r.size() ? "" : r[c];
    }
};

// ---- the recording ---------------------------------------------------------------------------------

struct ImuRow {
    float a[3], g[3];
    float gps;
};
struct Second {
    double lat, lon;
    float hdop;
    int sats, hr;
};
struct Fix {
    uint32_t tick;
    float speed;
};
struct Live {
    double t;
    int oar;  // oarIndex()
    float angle, feather, tilt;
};
struct Stroke {
    double catchT, finishT, announceT;
    float catchDeg, finishDeg, recoveryS, featherDeg, driveTilt, recoveryTilt;
    int featherMs, squareMs, rssi, battery;
};

struct Recording {
    std::vector<ImuRow> imu;
    std::vector<Second> sec;
    std::vector<Fix> fixes;
    std::vector<Live> live;
    std::vector<Live> track[OARS];  // the same, for each oar
    std::vector<Stroke> strokes[OARS];
    uint16_t stick[OARS] = {};  // the stick's id, 0 for no stick
    time_t startUtc = 0;
};

Recording rec;
std::string lastError;

int finite(double v, int fallback) { return std::isfinite(v) ? (int)lround(v) : fallback; }

double bearingDeg(double lat1, double lon1, double lat2, double lon2) {
    double p1 = lat1 * PI_F / 180, p2 = lat2 * PI_F / 180, dl = (lon2 - lon1) * PI_F / 180;
    double y = sin(dl) * cos(p2), x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
    double b = atan2(y, x) * 180 / PI_F;
    return b < 0 ? b + 360 : b;
}

bool fail(const char* why) {
    lastError = why;
    return false;
}

bool build(Recording& r, const char* imuText, const char* secondsText, const char* oarsText,
           const char* oarliveText, const char* infoText) {
    Csv imu, sec;
    if (!imu.parse(imuText)) return fail("the IMU file is missing");
    if (!sec.parse(secondsText)) return fail("the seconds file is missing");
    static const char* const imuCols[] = {"ax_g", "ay_g", "az_g", "gx_dps", "gy_dps", "gz_dps", "gps_mps"};
    int ic[7];
    for (int i = 0; i < 7; i++)
        if ((ic[i] = imu.col(imuCols[i])) < 0) return fail("the IMU file lacks a column");
    if (imu.rows.size() < 500) return fail("the IMU file is too short");
    r.imu.reserve(imu.rows.size());
    for (const auto& row : imu.rows) {
        ImuRow m;
        for (int k = 0; k < 3; k++) {
            m.a[k] = (float)Csv::num(row, ic[k]);
            m.g[k] = (float)Csv::num(row, ic[3 + k]);
        }
        m.gps = (float)Csv::num(row, ic[6]);
        if (!std::isfinite(m.a[0] + m.a[1] + m.a[2] + m.g[0] + m.g[1] + m.g[2])) return fail("a bad IMU row");
        r.imu.push_back(m);
    }

    int sLat = sec.col("lat"), sLon = sec.col("lon"), sHdop = sec.col("hdop"), sSats = sec.col("sats"),
        sHr = sec.col("hr_bpm"), sSpeed = sec.col("speed_mps"), sUtc = sec.col("utc");
    if (sLat < 0 || sLon < 0) return fail("the seconds file lacks a position");
    int lastHr = 0;
    for (const auto& row : sec.rows) {
        Second s;
        s.lat = Csv::num(row, sLat);
        s.lon = Csv::num(row, sLon);
        if (!std::isfinite(s.lat + s.lon)) return fail("a bad position");
        s.hdop = (float)(std::isfinite(Csv::num(row, sHdop)) ? Csv::num(row, sHdop) : 1.0);
        s.sats = finite(Csv::num(row, sSats), 12);
        lastHr = s.hr = finite(Csv::num(row, sHr), lastHr);
        r.sec.push_back(s);
    }
    if (r.sec.size() < 2) return fail("the seconds file is too short");

    // The start time: the info file's, else the first second's.
    auto parseUtc = [](const char* text) -> time_t {
        struct tm tmv = {};
        return text && strptime(text, "%Y-%m-%dT%H:%M:%SZ", &tmv) ? timegm(&tmv) : 0;
    };
    if (infoText) {
        Csv info;
        if (info.parse(infoText))
            for (const auto& row : info.rows)
                if (row.size() > 1 && !strcmp(row[0], "start_utc")) r.startUtc = parseUtc(row[1]);
    }
    if (!r.startUtc && !sec.rows.empty()) r.startUtc = parseUtc(Csv::str(sec.rows[0], sUtc));
    if (!r.startUtc) r.startUtc = 1765527352;  // 2026-12-12T08:15:52Z

    // The receiver's fixes: the IMU file keeps the speed it was given, so a fix is made wherever that changes.
    // That is the receiver's own rate (10 Hz). A recording without it gets a fix every 100 ms from the seconds.
    size_t n = r.imu.size();
    float prev = -2;
    for (size_t k = 0; k < n; k++) {
        float g = r.imu[k].gps;
        if (g >= 0 && g != prev) r.fixes.push_back({(uint32_t)(k ? k - 1 : 0), g});
        if (g >= 0) prev = g;
    }
    if (r.fixes.size() < 20) {
        r.fixes.clear();
        for (size_t k = 0; k < n; k += 10) {
            size_t s = std::min<size_t>(k / 100, r.sec.size() - 1);
            double v = Csv::num(sec.rows[s], sSpeed);
            r.fixes.push_back({(uint32_t)k, (float)(std::isfinite(v) ? v : 0)});
        }
    }

    // The oar sticks.
    Csv oarsCsv, live;
    if (oarsText && oarsCsv.parse(oarsText) && oarliveText && live.parse(oarliveText)) {
        int lt = live.col("t_s"), ls = live.col("seat"), la = live.col("angle_deg"), lf = live.col("feather_deg"),
            ltl = live.col("tilt_deg");
        if (lt < 0 || ls < 0 || la < 0) return fail("the oar angle file lacks a column");
        // Which oar a row is about. Older recordings have no side column: one stick per seat, a single.
        auto oarOf = [&r](const Csv& csv, const std::vector<const char*>& row, int seatCol) {
            int seat = finite(Csv::num(row, seatCol), 0) - 1;
            if (seat < 0 || seat >= SEATS) return -1;
            const char* name = Csv::str(row, csv.col("side"));
            oars::Side side = !strcmp(name, "port") ? oars::Side::Port
                              : !strcmp(name, "starboard") ? oars::Side::Starboard : oars::Side::Single;
            int k = oarIndex(seat, side);
            if (!r.stick[k]) {
                const char* id = Csv::str(row, csv.col("stick"));
                char* end = nullptr;
                unsigned long v = strtoul(id, &end, 16);
                r.stick[k] = strlen(id) == 4 && !*end && v ? (uint16_t)v : (uint16_t)(0x5101 + k);
            }
            return k;
        };
        for (const auto& row : live.rows) {
            double t = Csv::num(row, lt), a = Csv::num(row, la);
            if (!std::isfinite(t + a)) continue;
            int k = oarOf(live, row, ls);
            if (k < 0) continue;
            r.live.push_back({t, k, (float)a, (float)Csv::num(row, lf), (float)Csv::num(row, ltl)});
        }
        std::stable_sort(r.live.begin(), r.live.end(), [](const Live& a, const Live& b) { return a.t < b.t; });
        for (const auto& l : r.live) r.track[l.oar].push_back(l);
        int os = oarsCsv.col("seat"), oc = oarsCsv.col("catch_t_s"), of = oarsCsv.col("finish_t_s"),
            ocd = oarsCsv.col("catch_deg"), ofd = oarsCsv.col("finish_deg"), orc = oarsCsv.col("recovery_s"),
            orssi = oarsCsv.col("rssi"), obat = oarsCsv.col("battery_pct"), ofe = oarsCsv.col("feather_deg"),
            ofm = oarsCsv.col("feather_ms"), osm = oarsCsv.col("square_ms"), odt = oarsCsv.col("drive_tilt_deg"),
            ort = oarsCsv.col("recovery_tilt_deg");
        if (os < 0 || oc < 0 || of < 0 || ocd < 0 || ofd < 0) return fail("the oar stroke file lacks a column");
        for (const auto& row : oarsCsv.rows) {
            Stroke s;
            s.catchT = Csv::num(row, oc);
            s.finishT = Csv::num(row, of);
            s.catchDeg = (float)Csv::num(row, ocd);
            s.finishDeg = (float)Csv::num(row, ofd);
            if (!std::isfinite(s.catchT + s.finishT + s.catchDeg + s.finishDeg)) continue;
            s.announceT = s.finishT + 0.05;
            s.recoveryS = (float)(std::isfinite(Csv::num(row, orc)) ? Csv::num(row, orc) : 0);
            s.rssi = finite(Csv::num(row, orssi), -70);
            s.battery = finite(Csv::num(row, obat), 80);
            s.featherDeg = (float)Csv::num(row, ofe);
            s.featherMs = finite(Csv::num(row, ofm), oarproto::NONE16);
            s.squareMs = finite(Csv::num(row, osm), oarproto::NONE16);
            s.driveTilt = (float)Csv::num(row, odt);
            s.recoveryTilt = (float)Csv::num(row, ort);
            int k = oarOf(oarsCsv, row, os);
            if (k >= 0) r.strokes[k].push_back(s);
        }
        for (auto& v : r.strokes)
            std::sort(v.begin(), v.end(), [](const Stroke& a, const Stroke& b) { return a.announceT < b.announceT; });
    }
    return true;
}

// ---- playing it ------------------------------------------------------------------------------------

uint64_t tickNo = 0;      // 10 ms steps since the start; never goes back, also when the recording starts over
uint64_t loopTick0 = 0;   // the step at which the recording last started
size_t fixPtr = 0, livePtr = 0, trackPtr[OARS] = {}, strokePtr[OARS] = {};
bool jumpNext = true;     // the next fix is the first of a pass: the boat has been put back at the start
int loops = 0;
int hrNow = 0;
bool begun = false;

struct StickTx {
    uint8_t seq = 0, strokeNo = 0;
    bool announced = false;
    double catchAbs = 0, finishAbs = 0;
    Stroke s;
    int battery = 80, rssi = -70;
};
StickTx tx[OARS];

void sendOar(const Live& l, double loopAbs) {
    StickTx& q = tx[l.oar];
    const auto& list = rec.strokes[l.oar];
    while (strokePtr[l.oar] < list.size() && list[strokePtr[l.oar]].announceT <= l.t) {
        const Stroke& s = list[strokePtr[l.oar]++];
        q.s = s;
        q.announced = true;
        q.strokeNo++;
        q.catchAbs = loopAbs + s.catchT;
        q.finishAbs = loopAbs + s.finishT;
        q.battery = s.battery;
        q.rssi = s.rssi;
    }
    double now = loopAbs + l.t;
    oarproto::Packet2 p{};
    p.magic = oarproto::MAGIC;
    p.version = oarproto::VERSION_2;
    p.id = rec.stick[l.oar];
    p.seq = q.seq++;
    p.ms = (uint32_t)llround(now * 1000.0) + 50000u * (uint32_t)(l.oar + 1);
    p.battery = (uint8_t)q.battery;
    p.angleDeci = (int16_t)lroundf(l.angle * 10.0f);
    p.flags = oarproto::FLAG_ZEROED;
    if (std::isfinite(l.feather) && std::isfinite(l.tilt)) {
        p.flags |= oarproto::FLAG_BLADE;
        p.featherDeci = (int16_t)lroundf(l.feather * 10.0f);
        p.tiltDeci = (int16_t)lroundf(l.tilt * 10.0f);
    }
    if (q.announced) {
        p.flags |= oarproto::FLAG_STROKE;
        p.strokeNo = q.strokeNo;
        const Stroke& s = q.s;
        switch (p.seq % oarproto::PAGES) {
            case oarproto::PAGE_TIMES:
                p.times.catchAgoMs = (uint16_t)fmin(65000.0, fmax(0.0, (now - q.catchAbs) * 1000.0));
                p.times.finishAgoMs = (uint16_t)fmin(65000.0, fmax(0.0, (now - q.finishAbs) * 1000.0));
                p.times.recoveryMs = (uint16_t)lroundf(s.recoveryS * 1000.0f);
                break;
            case oarproto::PAGE_ANGLES:
                p.angles.catchDeci = (int16_t)lroundf(s.catchDeg * 10.0f);
                p.angles.finishDeci = (int16_t)lroundf(s.finishDeg * 10.0f);
                p.angles.featherDeci = std::isfinite(s.featherDeg) ? (int16_t)lroundf(s.featherDeg * 10.0f)
                                                                    : oarproto::NONE16;
                break;
            default:
                p.blade.squareMs = (int16_t)s.squareMs;
                p.blade.featherMs = (int16_t)s.featherMs;
                p.blade.driveTiltHalf = std::isfinite(s.driveTilt) ? (int8_t)lroundf(s.driveTilt * 2.0f) : oarproto::NONE8;
                p.blade.recoveryTiltHalf =
                    std::isfinite(s.recoveryTilt) ? (int8_t)lroundf(s.recoveryTilt * 2.0f) : oarproto::NONE8;
                break;
        }
    }
    oars::demoIngest2(p.id, p, q.rssi, board::nowUs());
}

// A smooth curve through y1 (at 0) and y2 (at 1), with the readings around them. It never overshoots a
// reading, so an oar turns at the catch and the finish where the stick said it did.
float curve(float y0, float y1, float y2, float y3, double h0, double h1, double h2, float w) {
    float d0 = (float)((y1 - y0) / h0), d1 = (float)((y2 - y1) / h1), d2 = (float)((y3 - y2) / h2);
    auto slope = [](float a, float b) { return a * b <= 0 ? 0.0f : 2 * a * b / (a + b); };
    float m1 = slope(d0, d1) * (float)h1, m2 = slope(d1, d2) * (float)h1;
    float w2 = w * w, w3 = w2 * w;
    return (2 * w3 - 3 * w2 + 1) * y1 + (w3 - 2 * w2 + w) * m1 + (3 * w2 - 2 * w3) * y2 + (w3 - w2) * m2;
}

// The sticks send about 20 readings a second, some of which never arrive. Drawn as they come the oars
// stutter, so between two readings the screens get the point on the curve. Only the picture: strokes, timing
// and signal come from the packets.
void showOars(double t) {
    const double length = rec.imu.size() * TICK_S;
    for (int k = 0; k < OARS; k++) {
        const auto& v = rec.track[k];
        const int n = (int)v.size();
        if (n < 4 || (!loops && t < v[0].t)) continue;
        // The recording is a loop: before the first reading comes the last one.
        auto at = [&](int i) {
            Live l = v[(i + n) % n];
            if (i < 0) l.t -= length;
            if (i >= n) l.t += length;
            return l;
        };
        size_t& p = trackPtr[k];
        while ((int)p < n && v[p].t <= t) p++;  // the first reading after t
        const int i = (int)p;
        const Live a = at(i - 2), b = at(i - 1), c = at(i), d = at(i + 1);
        const double h0 = b.t - a.t, h1 = c.t - b.t, h2 = d.t - c.t;
        // Not across a silence, or a stick that changed its zero.
        if (h0 <= 0 || h1 <= 0 || h2 <= 0 || h1 > 0.5 || fabsf(c.angle - b.angle) > 60) continue;
        const float w = (float)std::min(1.0, std::max(0.0, (t - b.t) / h1));
        float feather = b.feather;
        if (std::isfinite(a.feather + b.feather + c.feather + d.feather) && fabsf(c.feather - b.feather) < 150)
            feather = curve(a.feather, b.feather, c.feather, d.feather, h0, h1, h2, w);
        oars::demoShow(rec.stick[k], curve(a.angle, b.angle, c.angle, d.angle, h0, h1, h2, w), feather);
    }
}

void publishFix(const Fix& f, double tSec, bool jumped) {
    size_t i = std::min<size_t>((size_t)tSec, rec.sec.size() - 2);
    double w = std::min(1.0, tSec - (double)i);
    const Second &a = rec.sec[i], &b = rec.sec[i + 1];
    gps::DemoFix d;
    d.lat = a.lat + (b.lat - a.lat) * w;
    d.lon = a.lon + (b.lon - a.lon) * w;
    d.speed = f.speed;
    d.course = (float)bearingDeg(a.lat, a.lon, b.lat, b.lon);
    d.hdop = a.hdop;
    d.sats = a.sats;
    time_t utc = rec.startUtc + (time_t)((double)tickNo * TICK_S);
    struct tm tmv;
    gmtime_r(&utc, &tmv);
    d.year = (uint16_t)(tmv.tm_year + 1900);
    d.month = (uint8_t)(tmv.tm_mon + 1);
    d.day = (uint8_t)tmv.tm_mday;
    d.hour = (uint8_t)tmv.tm_hour;
    d.minute = (uint8_t)tmv.tm_min;
    d.second = (uint8_t)tmv.tm_sec;
    gps::demoFix(d, jumped);
}

void restart() {
    loopTick0 = tickNo;
    fixPtr = livePtr = 0;
    for (auto& p : trackPtr) p = 0;
    for (auto& p : strokePtr) p = 0;
    jumpNext = true;
}

int settlePasses = 1;
constexpr size_t SPLASH_TICKS = 150;  // SPLASH_MS in main.cpp

void play();

void settle(size_t n) {
    for (size_t i = 0; i < n; i++) {
        demo::advanceUs(TICK_US);
        play();
        metrics::update();
        oars::update();
    }
}

bool install(Recording&& next, bool behindSplash = false) {
    rec = std::move(next);
    for (auto& q : tx) q = StickTx{};
    oars::Assignments crew;
    for (int s = 0; s < SEATS; s++) {
        const uint16_t port = rec.stick[oarIndex(s, oars::Side::Port)],
                       starboard = rec.stick[oarIndex(s, oars::Side::Starboard)];
        crew.sculling[s] = port || starboard;
        crew.assign(s, oars::Side::Port, port);
        crew.assign(s, oars::Side::Starboard, starboard);
        crew.assign(s, oars::Side::Single, rec.stick[oarIndex(s, oars::Side::Single)]);
    }
    oars::demoCrew(crew);
    loops = 0;
    restart();
    const size_t all = rec.imu.size() * (size_t)settlePasses;
    if (behindSplash && all) {
        settle(all - SPLASH_TICKS);  // the rest is rowed behind the splash
        loops = -1;
    } else {
        settle(all);
        restart();
        loops = 0;
    }
    hrNow = rec.sec.empty() ? 0 : rec.sec[0].hr;
    return true;
}

void play() {
    size_t n = rec.imu.size();
    if (!n) return;
    uint64_t sinceStart = tickNo - loopTick0;
    if (sinceStart >= n) {
        loops++;
        restart();
        sinceStart = 0;
    }
    size_t pos = (size_t)sinceStart;
    double lt = pos * TICK_S;
    double loopAbs = (double)loopTick0 * TICK_S;

    while (fixPtr < rec.fixes.size() && rec.fixes[fixPtr].tick <= pos) {
        const Fix& f = rec.fixes[fixPtr++];
        publishFix(f, f.tick * TICK_S, jumpNext);
        jumpNext = false;
    }
    if (!rec.sec.empty()) hrNow = rec.sec[std::min<size_t>((size_t)lt, rec.sec.size() - 1)].hr;
    while (livePtr < rec.live.size() && rec.live[livePtr].t <= lt + 1e-6) sendOar(rec.live[livePtr++], loopAbs);
    showOars(lt + demo::leadMs * 0.001);

    const ImuRow& m = rec.imu[pos];
    imu::step(board::nowS(), m.a[0], m.a[1], m.a[2], m.g[0], m.g[1], m.g[2]);
    tickNo++;
}

// The files that come with the demo (demo/data, embedded by the Makefile).
std::string readFile(const char* path) {
    std::string out;
    if (FILE* f = fopen(path, "rb")) {
        char chunk[16384];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) out.append(chunk, n);
        fclose(f);
    }
    return out;
}

}  // namespace

namespace demo {

void replayBegin() {
    if (begun) return;
    begun = true;
    const Settings& s = settings::get();
    imu::begin(s.strokeParams(), s.fusion);
    gps::begin();
    oars::begin();
    hr::begin();
    metrics::begin();
    std::string imu = readFile("/data/S0063_60s_imu.csv"), sec = readFile("/data/S0063_60s_seconds.csv"),
                oarsT = readFile("/data/S0063_60s_oars.csv"), live = readFile("/data/S0063_60s_oarlive.csv"),
                info = readFile("/data/S0063_60s_info.csv");
    Recording next;
    if (build(next, imu.c_str(), sec.c_str(), oarsT.c_str(), live.c_str(), info.c_str())) install(std::move(next), true);
    else fprintf(stderr, "[demo] bundled recording: %s\n", lastError.c_str());
}

// The recording starts when the rowing screens do. Behind the splash the crew keeps rowing the end of it, so
// the stroke detector does not see a pause; a cold start waits for the splash instead.
void replayTick() {
    if (settlePasses || !startup::active()) play();
}

int replayHr() { return hrNow; }

}  // namespace demo

extern "C" {

// The data format of the recording files this build reads (docs/tablet-demo-protocol.md of the analysis site).
EMSCRIPTEN_KEEPALIVE int demo_format() { return FORMAT; }

// Replaces the recording with one from the card files given as text: `imu`, `seconds`, `oars` and `oarlive`
// are the _imu.csv, _seconds.csv, _oars.csv and _oarlive.csv files, `info` the _info.csv file (optional).
// `oars` and `oarlive` may be empty or null for a recording without oar sensors. Plays it once with no screen,
// so the detector and the tiles are settled, and leaves it at its start. Returns 0, or a negative number and a
// message in demo_error() (see demo_set_settle): -1 for a format this build does not read, -2 for a file that cannot be read.
// The firmware's own state (strokes of a training, distance since boot) is kept: load it before a training.
EMSCRIPTEN_KEEPALIVE int demo_load_session(int format, const char* imu, const char* seconds, const char* oars,
                                           const char* oarlive, const char* info) {
    if (format != FORMAT) {
        lastError = "this player reads format " + std::to_string(FORMAT) + ", not " + std::to_string(format);
        return -1;
    }
    Recording next;
    if (!build(next, imu, seconds, oars, oarlive, info)) return -2;
    install(std::move(next));
    lastError.clear();
    return 0;
}

// How many times the next recording is played with no screen before it starts: 1 (the default) so that the
// stroke detector has settled and the tiles have values at the first frame, 0 for a cold start as the tablet
// had when it recorded it. Call it before demo_init() to change the bundled recording's start.
EMSCRIPTEN_KEEPALIVE void demo_set_settle(int passes) { settlePasses = passes < 0 ? 0 : passes > 5 ? 5 : passes; }

EMSCRIPTEN_KEEPALIVE const char* demo_error() { return lastError.c_str(); }

// Readings for checks and for the page: 0 strokes, 1 average stroke rate (spm) and 2 distance (m) of the
// training or row now (or the last one), 3 its time (s), 4 heart rate now, 5 the position in the recording
// (s), 6 recordings played to the end so far, 7 length of the recording (s), 8 the boat's latitude and
// 9 its longitude, 10 the stroke rate now, 11 metres travelled since the tablet started, 12 the state of the
// recording (0 ready, 1 running, 2 stopped), 13 the state of a training (0 none, 1 running, 2 finished) and
// 14 what is left of its effort (s or m, -1 outside an effort).
EMSCRIPTEN_KEEPALIVE double demo_metric(int which) {
    metrics::View v = metrics::view();
    gps::Snapshot g = gps::get();
    switch (which) {
        case 0: return v.strokes;
        case 1: return v.avgRate;
        case 2: return v.distance;
        case 3: return v.elapsed;
        case 4: return v.hr;
        case 5: return rec.imu.empty() ? 0 : (double)((tickNo - loopTick0) % rec.imu.size()) * TICK_S;
        case 6: return std::max(0, loops);
        case 7: return rec.imu.size() * TICK_S;
        case 8: return g.lat;
        case 9: return g.lon;
        case 10: return v.rate;
        case 11: return g.distance;
        case 12: return (int)v.state;
        case 13: return training::session::active() ? 1 : training::session::finished() ? 2 : 0;
        case 14: return training::session::view().remaining;
    }
    return 0;
}

// The oar of a seat (0 is the bow seat): 0 online (1 or 0), 1 strokes received, 2 the angle now (deg, as the
// stick measures it), 3 the angle as drawn once the crew is lined up, 4 and 5 catch and finish angle of the
// last stroke compared with the stroke seat, 6 the same stroke's arc, 7 how much later than the stroke seat
// its catch was (ms, 0 until compared), 8 a sculling seat, 9 and 10 its port and starboard stick online, 11 and
// 12 their angles as drawn.
EMSCRIPTEN_KEEPALIVE double demo_oar_metric(int seat, int which) {
    if (seat < 0 || seat >= oars::MAX_SEATS) return 0;
    oars::View v = oars::view();
    const oars::SeatView& s = v.seat[seat];
    switch (which) {
        case 0: return s.online ? 1 : 0;
        case 1: return s.strokes;
        case 2: return s.angleDeg;
        case 3: return s.fanDeg;
        case 4: return s.catchDeg;
        case 5: return s.finishDeg;
        case 6: return s.arcDeg;
        case 7: return s.catchOffsetMs;
        case 8: return s.sculling;
        case 9: return s.port.online;
        case 10: return s.starboard.online;
        case 11: return s.port.fanDeg;
        case 12: return s.starboard.fanDeg;
    }
    return 0;
}
}
