#include "metrics.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include "board.h"
#include "cloud.h"
#include "config.h"
#include "efficiency.h"
#include "stroke_anatomy.h"
#include "gps_nav.h"
#include "imu_stroke.h"
#include "i18n.h"
#include "logger.h"
#include "oar_control.h"
#include "oars.h"
#include "ota.h"
#include "rtclock.h"
#include "settings.h"
#include "training_session.h"

namespace metrics {

namespace {

struct SpeedSample {
    int64_t tUs;
    float speed;
    bool valid;
};

View v;
feedback::Pace pace;
feedback::History history;
session_sync::Intent recordingIntent;
SpeedSample speeds[cfg::SPEED_HISTORY];
int speedHead = 0;
int speedCount = 0;
uint32_t lastGpsUpdates = 0;
gps::Snapshot gpsNow;

double prevCatch = -1;
double prevFused = -1;
float strokeSplit = 0;

// Displayed split is the speed over the last few strokes, averaged as distance
// over time. One stroke of GPS speed swings with the catch and the drive.
struct PaceSample {
    float interval;
    float speed;
};
PaceSample paces[cfg::SPLIT_AVG_STROKES];
int paceHead = 0;
int paceCount = 0;

void clearPace() { paceHead = paceCount = 0; }

float ratios[cfg::TECHNIQUE_AVG_STROKES], checks[cfg::TECHNIQUE_AVG_STROKES],
    bounces[cfg::TECHNIQUE_AVG_STROKES];
int techHead = 0, techCount = 0;

int64_t startUs = 0;
double startDistance = 0;
double rateSum = 0;
int rateCount = 0;
int lastLoggedSecond = -1;

int64_t lapStartUs = 0;
double lapStartDistance = 0;
int lapStrokes = 0;
double lapRateSum = 0;
int lapRateCount = 0;

// Heart rate, one sample per logged second.
double hrSum = 0, lapHrSum = 0;
int hrCount = 0, lapHrCount = 0, lapMaxHr = 0;

void pushSpeed(int64_t t, float s, bool valid) {
    speeds[speedHead] = {t, s, valid};
    speedHead = (speedHead + 1) % cfg::SPEED_HISTORY;
    if (speedCount < cfg::SPEED_HISTORY) speedCount++;
}

// Mean GPS speed over [fromUs, toUs]; returns -1 if there aren't enough good samples.
float meanSpeed(int64_t fromUs, int64_t toUs, bool& continuous) {
    int64_t newer = toUs;
    continuous = true;
    double sum = 0;
    int n = 0;
    for (int i = 0; i < speedCount; i++) {
        const SpeedSample& s = speeds[(speedHead - 1 - i + cfg::SPEED_HISTORY) % cfg::SPEED_HISTORY];
        if (s.tUs < fromUs) break;
        if (s.tUs > toUs) continue;
        if (!s.valid) return -1;
        if (newer - s.tUs > 450000) continuous = false;
        newer = s.tUs;
        sum += s.speed;
        n++;
    }
    if (newer - fromUs > 450000) continuous = false;
    return n >= 3 ? (float)(sum / n) : -1;
}

float splitFromSpeed(float s) { return s >= cfg::MIN_SPLIT_SPEED_MPS ? 500.0f / s : 0; }

float smoothedSplit() {
    double dist = 0, time = 0;
    for (int i = 0; i < paceCount; i++) {
        dist += (double)paces[i].speed * paces[i].interval;
        time += paces[i].interval;
    }
    return time > 0 ? splitFromSpeed((float)(dist / time)) : 0;
}

float avgOf(const float* a) {
    float sum = 0;
    int n = 0;
    for (int i = 0; i < techCount; i++) {
        if (a[i] > 0) {
            sum += a[i];
            n++;
        }
    }
    return n ? sum / n : 0;
}

// Session average split: updated once per stroke (and once per second while not rowing, plus on stop)
// so it does not jump between GPS fixes or swing with the drive/recovery cycle.
void updateAvgSplit(int64_t nowUs, bool matchGpsFix) {
    double dist = gpsNow.distance - startDistance;
    if (dist <= 10 || v.strokes <= 0) {
        v.avgSplit = 0;
        return;
    }
    int64_t tUs = (matchGpsFix && gpsNow.fix && gpsNow.lastFixUs > startUs) ? gpsNow.lastFixUs : nowUs;
    float elapsed = (float)((tUs - startUs) * 1e-6);
    v.avgSplit = elapsed > 0 ? elapsed * 500.0f / (float)dist : 0;
}

void onStroke(const StrokeEvent& ev) {
    // The IMU task queues the cycle ahead of the stroke, so this matches it.
    static anatomy::Cycle cycle;
    bool haveCycle = imu::popCycle(cycle);

    int64_t catchUs = (int64_t)(ev.catchTime * 1e6);
    bool continuous = false;
    float meanV = -1;
    float dps = 0;
    float rawSplit = 0;
    bool fused = false;

    if (ev.interval > 0 && prevCatch > 0) {
        meanV = meanSpeed((int64_t)(prevCatch * 1e6), catchUs, continuous);
        rawSplit = meanV > 0 ? splitFromSpeed(meanV) : 0;
        if (meanV > 0) {
            paces[paceHead] = {ev.interval, meanV};
            paceHead = (paceHead + 1) % cfg::SPLIT_AVG_STROKES;
            if (paceCount < cfg::SPLIT_AVG_STROKES) paceCount++;
            strokeSplit = smoothedSplit();
        } else if (paceCount == 0) {
            strokeSplit = 0;
        }
        if (settings::get().fusion && ev.fusedDistanceM >= 0 && prevFused >= 0) {
            dps = (float)(ev.fusedDistanceM - prevFused);
            fused = true;
        } else if (meanV > 0) {
            dps = meanV * ev.interval;
        }
    } else {
        rawSplit = 0;
        strokeSplit = 0;
        clearPace();
    }
    // A stroke event closes the cycle that began at prevCatch. Do not mix
    // samples across pauses, the start of a recording or missed catches.
    int64_t previousUs = (int64_t)(prevCatch * 1e6);
    bool valid = prevCatch > 0 && ev.interval > 0 && !ev.rescued &&
                 fabs(ev.catchTime - prevCatch - ev.interval) < .06 &&
                 (v.state != State::Running || previousUs >= startUs);
    v.response = pace.add(gpsNow.lat, gpsNow.lon, ev.interval,
                          valid && continuous && gpsNow.fix && fabsf(ev.rateSpm - 60.f/ev.interval) < 2.5f ? meanV : 0);
    if (valid && v.state != State::Stopped) {
        const auto timing = oars::catchTiming(previousUs);
        int run = timing.reversalUs ? imu::transitionMs(timing.reversalUs) : 0;
        v.connection = history.add(timing.roster, timing.reversalUs, run, timing.squareMs);
    } else {
        history.gap();
        v.connection = {};
    }

    prevCatch = ev.catchTime;
    prevFused = ev.fusedDistanceM;
    v.dps = dps;
    v.dpsFused = fused;

    float ratio = ev.driveTime > 0 ? ev.recoveryTime / ev.driveTime : 0;
    ratios[techHead] = ratio;
    checks[techHead] = ev.checkMg;
    bounces[techHead] = ev.bounceMg;
    techHead = (techHead + 1) % cfg::TECHNIQUE_AVG_STROKES;
    if (techCount < cfg::TECHNIQUE_AVG_STROKES) techCount++;
    v.ratio = avgOf(ratios);
    v.checkMg = avgOf(checks);
    v.bounceMg = avgOf(bounces);
    if (ev.interval > 0) efficiency::addStroke({ev.rateSpm, dps, ratio, ev.checkMg, ev.bounceMg});
    if (haveCycle && ev.interval > 0 && ev.driveTime > 0) anatomy::addStroke(cycle, ev.rateSpm, dps);

    Serial.printf("[stroke] #%lu rate %.1f int %.2fs drive %.2f rec %.2f split %.1f dps %.2f%s\n",
                  (unsigned long)ev.seq, ev.rateSpm, ev.interval, ev.driveTime, ev.recoveryTime,
                  strokeSplit, dps, fused ? " (fused)" : "");

    if (v.state != State::Running) return;
    v.strokes++;
    v.lastCatchUs = catchUs;
    // Only queued here; the session applies it from loop(), so a finishing training never stops the
    // recording inside this callback.
    training::session::onCatch(catchUs);
    lapStrokes++;
    if (ev.rateSpm > 0) {
        rateSum += ev.rateSpm;
        rateCount++;
        lapRateSum += ev.rateSpm;
        lapRateCount++;
        v.avgRate = (float)(rateSum / rateCount);
    }
    updateAvgSplit(board::nowUs(), true);
    char line[240];
    float elapsed = (float)((catchUs - startUs) * 1e-6);
    snprintf(line, sizeof(line),
             "%.2f,%d,%.1f,%.3f,%.3f,%.3f,%.2f,%.1f,%.2f,%.2f,%.1f,%.3f,%.1f,%.1f,%.7f,%.7f,%.3f,%d,%.1f\n",
             elapsed, v.strokes, ev.rateSpm, ev.interval, ev.driveTime, ev.recoveryTime, ratio, rawSplit,
             meanV > 0 ? meanV : 0, dps, v.distance, ev.peakDecelG, ev.checkMg, ev.bounceMg, gpsNow.lat,
             gpsNow.lon, ev.catchTime, ev.rescued ? 1 : 0, strokeSplit);
    logger::write(logger::Stream::Strokes, line);
}

void addHrSecond() {
    if (v.hr <= 0) return;
    hrSum += v.hr;
    hrCount++;
    lapHrSum += v.hr;
    lapHrCount++;
    if (v.hr > v.maxHr) v.maxHr = v.hr;
    if (v.hr > lapMaxHr) lapMaxHr = v.hr;
    v.avgHr = (float)(hrSum / hrCount);
}

void logSecond(int second) {
    char utc[24] = "";
    if (!rtclock::isoUtc(utc, sizeof(utc)) && gpsNow.timeValid) {
        snprintf(utc, sizeof(utc), "%04u-%02u-%02uT%02u:%02u:%02uZ", gpsNow.year, gpsNow.month,
                 gpsNow.day, gpsNow.hour, gpsNow.minute, gpsNow.second);
    }
    char hrText[8] = "";
    if (v.hr > 0) snprintf(hrText, sizeof(hrText), "%d", v.hr);
    char batText[8] = "";
    if (v.battery >= 0) snprintf(batText, sizeof(batText), "%d", v.battery);
    // Heap and Bluetooth state, so a Bluetooth drop can be checked against memory in the same row.
    hr::Diagnostics ble = hr::diagnostics();
    char line[240];
    snprintf(line, sizeof(line), "%d,%s,%.7f,%.7f,%.2f,%.1f,%.1f,%.1f,%.1f,%d,%s,%s,%u,%u,%s,%d,"
             "%d,%u,%u,%u,%d,%u,%u,%u\n", second, utc,
             gpsNow.lat, gpsNow.lon, gpsNow.speed, v.split, v.distance, v.rate, gpsNow.hdop,
             gpsNow.sats, batText, hrText,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), hr::stateName(v.hrState),
             oars::view().sensorsOnline, ble.scanning, (unsigned)ble.adverts, (unsigned)ble.retained,
             (unsigned)ble.errors, ble.lastError, (unsigned)ble.refreshes, (unsigned)ble.resets,
             (unsigned)ble.cancelled);
    logger::write(logger::Stream::Seconds, line);
}

void closeLap(int64_t nowUs) {
    Lap l;
    l.number = v.lapNumber;
    l.time = (float)((nowUs - lapStartUs) * 1e-6);
    l.distance = (float)(gpsNow.distance - lapStartDistance);
    l.avgSplit = l.distance > 1 && lapStrokes > 0 ? l.time * 500.0f / l.distance : 0;
    l.avgRate = lapRateCount ? (float)(lapRateSum / lapRateCount) : 0;
    l.strokes = lapStrokes;
    l.avgHr = lapHrCount ? (float)(lapHrSum / lapHrCount) : 0;
    l.maxHr = lapMaxHr;
    v.lastLap = l;
    v.hasLap = true;
    v.lapShownMs = millis();

    char hrText[16] = ",";
    if (l.avgHr > 0) snprintf(hrText, sizeof(hrText), "%.0f,%d", l.avgHr, l.maxHr);
    char line[160];
    snprintf(line, sizeof(line), "%d,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%s\n", l.number, v.elapsed, l.time,
             l.distance, l.avgSplit, l.avgRate, l.strokes, hrText);
    logger::write(logger::Stream::Laps, line);
    Serial.printf("[lap] %d time %.1f dist %.1f split %.1f rate %.1f hr %.0f/%d\n", l.number, l.time,
                  l.distance, l.avgSplit, l.avgRate, l.avgHr, l.maxHr);

    v.lapNumber++;
    lapStartUs = nowUs;
    lapStartDistance = gpsNow.distance;
    lapStrokes = 0;
    lapRateSum = 0;
    lapRateCount = 0;
    lapHrSum = 0;
    lapHrCount = 0;
    lapMaxHr = 0;
}

void clearSession() {
    v.distance = 0;
    v.elapsed = 0;
    v.avgSplit = 0;
    v.avgRate = 0;
    v.strokes = 0;
    v.lastCatchUs = 0;
    v.lapNumber = 1;
    v.hasLap = false;
    rateSum = 0;
    rateCount = 0;
    v.avgHr = 0;
    v.maxHr = 0;
    hrSum = 0;
    hrCount = 0;
    lastLoggedSecond = -1;
    pace.reset();
    history.reset();
    v.response = feedback::Response::Hidden;
    v.connection = {};
    efficiency::reset();
    anatomy::reset();
    clearPace();
}

void logInfo(const char* key, const char* fmt, ...) {
    char value[96], line[160];
    va_list args;
    va_start(args, fmt);
    vsnprintf(value, sizeof(value), fmt, args);
    va_end(args);
    snprintf(line, sizeof(line), "%s,%s\n", key, value);
    logger::write(logger::Stream::Info, line);
}

// Everything needed to replay this session offline with the same detector settings.
void logSessionInfo(int session) {
    const Settings& s = settings::get();
    gps::Snapshot g = gps::get();
#if SIM_MODE
    logInfo("build", "simulation");
#else
    logInfo("build", "hardware");
    if (recordingIntent.recording[0]) logInfo("strava_recording", "%s", recordingIntent.recording);
#endif
    logInfo("compiled", "%s %s", __DATE__, __TIME__);
    logInfo("session", "%d", session);
    logInfo("start_t_s", "%.3f", startUs * 1e-6);
    char utc[24];
    if (rtclock::isoUtc(utc, sizeof(utc))) {
        logInfo("start_utc", "%s", utc);
        logInfo("time_source", "%s", rtclock::source());
    } else if (g.timeValid) {
        logInfo("start_utc", "%04u-%02u-%02uT%02u:%02u:%02uZ", g.year, g.month, g.day, g.hour, g.minute,
                g.second);
        logInfo("time_source", "GPS");
    }
    logInfo("imu_rate_hz", "%.0f", cfg::IMU_RATE_HZ);
    logInfo("threshold_k", "%.2f", s.thresholdK);
    logInfo("threshold_floor_g", "%.3f", s.thresholdFloorG);
    logInfo("minima_threshold", "%d", s.useMinimaThreshold ? 1 : 0);
    logInfo("auto_threshold", "%d", s.autoThreshold ? 1 : 0);
    logInfo("fusion", "%d", s.fusion ? 1 : 0);
    logInfo("raw_log", "%d", s.rawLog ? 1 : 0);
    logInfo("ratio_shift", "%.1f", s.ratioShift);
    logInfo("crew", "%d", s.crew);
    logInfo("lang", "%s", i18n::code());
    logInfo("screen_flipped", "%d", s.flip ? 1 : 0);
    logInfo("bandpass_hz", "%.2f-%.2f", cfg::BANDPASS_LOW_HZ, cfg::BANDPASS_HIGH_HZ);
    logInfo("min_stroke_interval_s", "%.2f", cfg::MIN_STROKE_INTERVAL_S);
    logInfo("max_dip_duration_s", "%.2f", cfg::MAX_DIP_DURATION_S);
    logInfo("finish_fraction", "%.2f", cfg::FINISH_FRACTION);
    // How late the GPS speed was taken to be when this session began, and that it is then measured
    // as the session goes (the Analysis repository's replay.py uses these fields).
    logInfo("gps_speed_delay_s", "%.2f", imu::live().gpsLagS);
    logInfo("gps_lag_auto", "1");
    hr::Snapshot h = hr::get();
    if (h.name[0]) logInfo("hr_sensor", "%s", h.name);
    logInfo("heap_free_b_start", "%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    logInfo("heap_largest_b_start", "%u", (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

}  // namespace

void begin() { clearSession(); }

void update() {
    int64_t now = board::nowUs();
    gpsNow = gps::get();
    if (gpsNow.updates != lastGpsUpdates) {
        lastGpsUpdates = gpsNow.updates;
        pushSpeed(gpsNow.fix ? gpsNow.lastFixUs : now, gpsNow.speed, gpsNow.fix);
    }
    imu::setGpsSpeed(gpsNow.speed, gpsNow.fix);

    StrokeEvent ev;
    while (imu::popStroke(ev)) onStroke(ev);

    imu::Live live = imu::live();
    v.rate = live.rate;
    bool rowing = live.lastCatch > 0 && (now * 1e-6 - live.lastCatch) < cfg::STROKE_TIMEOUT_S;
    // A split only exists while strokes are being detected. Drifting or paddling slowly without
    // strokes shows no split.
    v.split = rowing && strokeSplit > 0 ? strokeSplit : 0;
    if (!gpsNow.fix) v.split = 0;
    if (!rowing || !gpsNow.fix || now - gpsNow.lastFixUs > 450000) {
        pace.reset();
        v.response = feedback::Response::Hidden;
    }
    if (!rowing) {
        history.gap();
        v.connection = {};
        v.dps = 0;
    }

    v.speed = gpsNow.speed;
    v.gpsConnected = gpsNow.connected;
    v.gpsFix = gpsNow.fix;
    v.sats = gpsNow.sats;
    v.hdop = gpsNow.hdop;
    v.gpsHz = gpsNow.updateHz;
    v.session = logger::sessionOpen() ? logger::sessionNumber() : -1;

    hr::Snapshot h = hr::get();
    v.hrState = h.state;
    v.hrConnected = h.state == hr::State::Connected;
    v.hr = h.bpm;

    if (v.state == State::Running) {
        v.elapsed = (float)((now - startUs) * 1e-6);
        v.distance = (float)(gpsNow.distance - startDistance);
        int sec = (int)v.elapsed;
        if (sec != lastLoggedSecond) {
            lastLoggedSecond = sec;
            if (!rowing) updateAvgSplit(now, false);
            addHrSecond();
            logSecond(sec);
        }
    }
}

void note(const char* key, const char* value) {
    if (!key || !value || !logger::sessionOpen()) return;
    char clean[96];
    size_t i = 0;
    for (const char* p = value; *p && i + 1 < sizeof(clean); p++) clean[i++] = (*p == ',' || *p == '\n') ? ' ' : *p;
    clean[i] = '\0';
    logInfo(key, "%s", clean);
}

void start() {
    if (v.state == State::Running || ota::installing() || oarctl::blocksRecording() || training::session::blocksStart()) return;
    clearSession();
    startUs = board::nowUs();
    startDistance = gps::get().distance;
    lapStartUs = startUs;
    lapStartDistance = startDistance;
    lapStrokes = 0;
    lapRateSum = 0;
    lapRateCount = 0;
    lapHrSum = 0;
    lapHrCount = 0;
    lapMaxHr = 0;
    recordingIntent = cloud::recordingStarted();
    int s = logger::startSession();
    if (s >= 0) logSessionInfo(s);
    v.state = State::Running;
    Serial.printf("[session] start, log session %d\n", s);
}

void stop() {
    if (v.state != State::Running) return;
    int64_t now = board::nowUs();
    update();
    training::session::beforeStop(now);
    updateAvgSplit(now, false);
    if (v.lapNumber > 1 || v.elapsed > 1) closeLap(now);
    v.state = State::Stopped;
    logger::endSession(recordingIntent);
    Serial.printf("[session] stop, %.1f s, %.1f m, %d strokes\n", v.elapsed, v.distance, v.strokes);
}

void lap() {
    if (v.state != State::Running || training::session::blocksLap()) return;
    closeLap(board::nowUs());
}

void reset() {
    if (v.state == State::Running) return;
    clearSession();
    v.state = State::Ready;
}

void setBattery(int pct) { v.battery = pct; }

View view() { return v; }

}  // namespace metrics
