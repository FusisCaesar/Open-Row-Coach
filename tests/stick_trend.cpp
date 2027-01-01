#include "../stick/src/oar_trend.h"

constexpr bool testTrend(int step, bool usb) {
    oarbat::Trend trend;
    int ma = 0;
    uint32_t now = UINT32_MAX - 90000;  // cross millis() wrap
    for (int i = 0; i < 165; ++i) {
        now += 2000;
        int change = step * (i / 30);
        trend.add(now, usb, 3800 + change * 4, 50 + change);
        if (i < 164 && trend.estimate(ma)) return false;
    }
    if (trend.seconds() != 300 || trend.deltaMv() != 20 * step) return false;
    if (trend.estimate(ma) != (step != 0) || ma != step * 150) return false;
    for (int i = 0; i < 15; ++i) trend.add(now += 2000, usb, 3800, 50);
    if (trend.seconds() != 300 || trend.estimate(ma)) return false;
    trend.add(now += 2000, !usb, 3900, 60);
    if (trend.count || trend.estimate(ma)) return false;
    trend.add(now += 2000, !usb, 0, 255);
    if (trend.reads) return false;
    trend.add(now += 2000, !usb, 3900, 60);
    trend.add(now += 6000, !usb, 3900, 60);
    return trend.reads == 1;
}

constexpr bool suppressed(bool powered, int change) {
    oarbat::Trend trend;
    for (int i = 0; i < 165; ++i)
        trend.add(i * 2000, powered, 3800, i < 150 ? 50 : 50 + change);
    int ma = 0;
    return trend.seconds() == 300 && !trend.estimate(ma);
}

static_assert(suppressed(true, 1));
static_assert(suppressed(true, -1));
static_assert(suppressed(false, 4));
static_assert(testTrend(1, true));
static_assert(testTrend(-1, false));
static_assert(testTrend(-1, true));  // dropping on USB
static_assert(testTrend(0, true));
int main() { return 0; }
