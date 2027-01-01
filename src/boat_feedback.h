#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace feedback {

enum class Response : uint8_t { Hidden, Steady, Faster, Slower };

// Each fix is the end of one cycle. The first provides only a starting position.
class Pace {
    struct Point { double lat, lon; float seconds, metres; };
    Point p[11]{};
    int used = 0;
public:
    void reset() { used = 0; }

    Response add(double lat, double lon, float seconds, float speed) {
        if (!std::isfinite(lat) || !std::isfinite(lon) || !(seconds >= 60.f/34 && seconds <= 60.f/16) ||
            !(speed > 1.8f && speed < 6)) {
            reset();
            return Response::Hidden;
        }
        if (used == 11) {
            for (int i = 1; i < 11; ++i) p[i-1] = p[i];
            --used;
        }
        p[used++] = {lat, lon, seconds, seconds * speed};
        if (used < 11) return Response::Hidden;

        const double scale = cos(p[5].lat * 0.017453292519943295);
        double x = (p[5].lon - p[0].lon) * scale, y = p[5].lat - p[0].lat;
        double u = (p[10].lon - p[5].lon) * scale, v = p[10].lat - p[5].lat;
        double product = sqrt((x*x + y*y) * (u*u + v*v));
        if (product <= 0 || x*u + y*v < 0.965925826 * product) return Response::Hidden; // 15 degrees

        float t[2]{}, d[2]{};
        for (int i = 1; i <= 10; ++i) {
            int k = i > 5;
            t[k] += p[i].seconds;
            d[k] += p[i].metres;
        }
        if (fabsf(300/t[1] - 300/t[0]) > 0.5f) return Response::Hidden;
        float ratio = (d[1] / t[1]) / (d[0] / t[0]);
        return ratio >= 1.03f ? Response::Faster : ratio <= .97f ? Response::Slower : Response::Steady;
    }
};

inline float median(float* a, int n) {
    std::sort(a, a+n);
    return (a[(n-1)/2] + a[n/2]) * .5f;
}

// Gravity-corrected surge at 100 Hz, from -20 to +440 ms relative to oar reversal.
// Integrate the smoothed samples to find when the hull starts gaining speed again.
inline int transitionMs(const float (&a)[47]) {
    float speed = 0, low = 0, prev = 0;
    int at = 0;
    for (int i = 0; i <= 42; ++i) {
        float sum = 0;
        for (int j = 0; j < 5; ++j) sum += a[i+j];
        if (i) speed += sum + prev; // constant scale does not affect the minimum
        prev = sum;
        if (speed < low) { low = speed; at = i; }
    }
    return at >= 2 && at < 42 ? at*10 : 0;
}

enum class State : uint8_t { Waiting, NoTiming, Learning, Settle, Ready };
struct Connection {
    State state = State::Waiting;
    float run = 0, square = 0, usualRun = 0, usualSquare = 0;
    bool cue = false;
    int references = 0;
};

class History {
    struct Stroke { float rate, run, square; };
    static constexpr int CAP = 160;
    Stroke history[CAP]{};
    int head = 0, count = 0, consecutive = 0, hold = 0;
    uint32_t crew = 0;
    int64_t previousUs = 0;
    const Stroke& back(int i) const { return history[(head + CAP - 1 - i) % CAP]; }
public:
    void reset() { gap(); head = count = 0; crew = 0; }
    void gap() { consecutive = hold = 0; previousUs = 0; }

    Connection add(uint32_t roster, int64_t reversalUs, float run, float square) {
        if (crew != roster) { reset(); crew = roster; }
        // Rate for this catch comes from the two oar reversals leading up to
        // it. The hull interval reported now belongs to the following stroke.
        int64_t dt = previousUs ? reversalUs - previousUs : 0;
        previousUs = reversalUs;
        Connection result;
        if (!reversalUs || !(run >= 20 && run <= 410 && square >= -300 && square <= 1000)) {
            consecutive = hold = 0;
            result.state = State::NoTiming;
            return result;
        }
        float rate = dt > 0 ? 60000000.f / dt : 0;
        if (rate < 16 || rate > 34) {
            consecutive = hold = 0;
            result.state = dt ? State::Settle : State::Learning;
            return result;
        }
        history[head] = {rate, run, square};
        head = (head + 1) % CAP;
        if (count < CAP) ++count;
        if (consecutive < 5) ++consecutive;
        result.state = State::Learning;
        if (consecutive < 5) return result;
        float rates[5], runs[5], squares[5];
        for (int i = 0; i < 5; ++i) {
            const auto& s = back(i);
            rates[i] = s.rate; runs[i] = s.run; squares[i] = s.square;
        }
        float mid = median(rates, 5);
        if (rates[4] - rates[0] > 1.5f) {
            hold = 0;
            result.state = State::Settle;
            return result;
        }
        float oldRun[40], oldSquare[40];
        int n = 0;
        for (int i = 5; i < count && n < 40; ++i) {
            const auto& s = back(i);
            if (fabsf(s.rate - mid) > 1) continue;
            oldRun[n] = s.run; oldSquare[n++] = s.square;
        }
        result.references = n;
        if (n < 12) { hold = 0; return result; }
        result.state = State::Ready;
        result.run = median(runs, 5);
        result.square = median(squares, 5);
        result.usualRun = median(oldRun, n);
        result.usualSquare = median(oldSquare, n);
        int lateRun = 0, lateSquare = 0;
        for (int i = 0; i < 5; ++i) {
            lateRun += runs[i] >= result.usualRun + 10;
            lateSquare += squares[i] <= result.usualSquare - 10;
        }
        if (lateRun >= 4 && lateSquare >= 4) hold = 3;
        result.cue = hold > 0;
        if (hold) --hold;
        return result;
    }
};
} // namespace feedback
