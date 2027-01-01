#pragma once

#include <stdint.h>

#include "stroke_detector.h"

namespace anatomy {
struct Cycle;
}

namespace imu {

struct Live {
    float rate = 0;
    uint32_t strokes = 0;
    double lastCatch = -1;
    float rms = 0;
    float skew = 0;
    int sign = 1;
    bool directionFromGps = false;
    float gpsCorrelation = 0;
    float gpsLagS = cfg::GPS_LAG_INITIAL_S;  // how late the GPS speed is, as far as is known
    bool gpsLagMeasured = false;             // false while it is still the starting value
    float gpsLagCorrelation = 0;
    float axis[3] = {};
    float gravity[3] = {};
    float accel[3] = {};
    float threshold = 0;
    float sampleHz = 0;
    uint32_t overruns = 0;
    bool fusionActive = false;
    float fusedSpeed = 0;
    double fusedDistance = 0;
};

struct PlotPoint {
    float surge;
    float threshold;
    uint8_t flags;  // bit0 catch, bit1 finish
};

void begin(const StrokeParams& p, bool fusionEnabled);
// One IMU sample (time in seconds, accelerometer in g, gyroscope in deg/s) through the detector, the speed
// fusion and the live state: everything the IMU task does every 10 ms. The browser demo calls it with the
// samples of a recording instead of the sensor.
void step(double t, float ax, float ay, float az, float gx, float gy, float gz);
void setParams(const StrokeParams& p);
void setFusionEnabled(bool on);
void setGpsSpeed(float speedMps, bool valid);

bool popStroke(StrokeEvent& ev);
// The cycle cut for the stroke most recently popped, if it had a finish.
bool popCycle(anatomy::Cycle& cycle);
Live live();
int transitionMs(int64_t reversalUs);  // 0 if the IMU window is unavailable

// Copies the newest `n` plot points (oldest first); returns how many were copied.
int copyPlot(PlotPoint* dst, int n);

}  // namespace imu
