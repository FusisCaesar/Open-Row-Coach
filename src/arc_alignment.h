#pragma once

// Display calibration only. A stick can start at an arbitrary angle, even
// half a turn out. Learn in its original coordinate system, before clipping
// the fan to +/-70 degrees. Never scale the sweep or shift the timing.
namespace oars {

struct ArcCentre {
    static constexpr int WINDOW = 5;
    float mids[WINDOW]{};
    int next = 0, count = 0;
    float middle = 0, halfArc = 0;
    bool manual = false;

    constexpr bool ready() const { return count >= 3; }

    constexpr void zeroHere(float angle) {
        manual = true;
        middle = angle;
    }

    constexpr void add(float catchDeg, float finishDeg, float drive) {
        if (manual) return;
        float arc = catchDeg - finishDeg;
        // As in the analysis site, ignore handling movements and long pauses.
        // Do accept displaced endpoints: their offset is what we need to learn.
        if (!(arc >= 45 && arc <= 130 && drive >= 0.2f && drive <= 4)) return;
        halfArc = arc * 0.5f;
        mids[next] = (catchDeg + finishDeg) * 0.5f;
        next = (next + 1) % WINDOW;
        if (count < WINDOW) ++count;
        float sorted[WINDOW]{};
        for (int i = 0; i < count; ++i) {
            int j = i;
            while (j && sorted[j - 1] > mids[i]) {
                sorted[j] = sorted[j - 1];
                --j;
            }
            sorted[j] = mids[i];
        }
        middle = 0.5f * (sorted[(count - 1) / 2] + sorted[count / 2]);
    }
};

struct CrewCentre {
    float sum = 0;
    float margin = 70;
    int count = 0;

    constexpr void include(const ArcCentre& seat, bool online) {
        if (!online || seat.manual || !seat.ready()) return;
        if (70 - seat.halfArc < margin) margin = 70 - seat.halfArc;
        // Only plausible centres vote, but correct even the outliers. In
        // S0047 a -178 degree seat would otherwise pull the entire crew over.
        if (seat.middle >= -25 && seat.middle <= 25) {
            sum += seat.middle;
            ++count;
        }
    }

    constexpr float shift(const ArcCentre& seat) const {
        if (seat.manual) return -seat.middle;
        if (!seat.ready()) return 0;
        float mean = count ? sum / count : 0;
        float target = mean > margin ? margin : mean < -margin ? -margin : mean;
        return target - seat.middle;
    }
};

}  // namespace oars
