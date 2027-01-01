#include "../src/startup_touch.h"

namespace {
struct Point {
    int state = 0, x = 0;
    constexpr bool wasPressed() const { return state == 1; }
    constexpr bool wasReleased() const { return state == 3; }
};

constexpr bool tapDuringDraw() {
    StartupTouch<Point> buffer;
    buffer.sample({1, 200});
    buffer.sample({2, 205});
    buffer.sample({3, 206});
    // A second impatient tap must not leak into another page.
    buffer.sample({1, 900});
    buffer.sample({2, 910});
    auto first = buffer.take();
    auto last = buffer.take();
    if (!first.wasPressed() || first.x != 200 || !last.wasReleased() || last.x != 206) return false;
    buffer.sample({3, 910});
    if (buffer.take().state) return false;
    buffer.sample({1, 800});
    if (buffer.take().x != 800) return false;
    buffer.sample({2, 805});
    if (buffer.take().x != 805) return false;
    buffer.sample({3, 810});
    return buffer.take().wasReleased() && !buffer.take().state;
}
static_assert(tapDuringDraw());
}
