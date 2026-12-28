#include <cassert>
#include "../src/boat_feedback.h"

using namespace feedback;

static Response straight(float speed, float seconds = 3.f) {
    Pace pace;
    for (int i = 0; i < 10; ++i)
        assert(pace.add(52 + i * .0001, 4, i > 5 ? seconds : 3, i > 5 ? speed : 4) == Response::Hidden);
    return pace.add(52.001, 4, seconds, speed);
}

int main() {
    assert(straight(4.16f) == Response::Faster);
    assert(straight(4.12f) == Response::Faster);
    assert(straight(3.88f) == Response::Slower);
    assert(straight(3.89f) == Response::Steady);
    assert(straight(3.84f) == Response::Slower);
    assert(straight(4.08f) == Response::Steady);
    assert(straight(4.16f, 2.9f) == Response::Hidden);
    assert(straight(4.16f, 2.95f) == Response::Faster);
    assert(straight(0) == Response::Hidden);
    Pace turn;
    for (int i = 0; i <= 10; ++i)
        assert(turn.add(52 + std::min(i,5)*.0001, 4 + std::max(i-5,0)*.0001, 3, 4) == Response::Hidden);
    assert(turn.add(52, 4, 3, NAN) == Response::Hidden);
    for (int i = 0; i < 10; ++i) assert(turn.add(52+i*.0001, 4, 3, 4) == Response::Hidden);

    float samples[47]{};
    assert(!transitionMs(samples));
    for (int i = 0; i < 47; ++i) samples[i] = i - 21.f;
    assert(transitionMs(samples) == 190);
    for (float& sample : samples) sample = -1;
    assert(!transitionMs(samples));

    History h;
    int64_t time = 0;
    auto stroke = [&](uint32_t crew, int rate, float run, float square) {
        time += 60000000 / rate;
        return h.add(crew, time, run, square);
    };
    assert(stroke(1, 20, 200, 150).state == State::Learning);
    for (int i = 0; i < 16; ++i)
        assert(stroke(1, 20, 200, 150).state == State::Learning);
    auto baseline = stroke(1, 20, 200, 150);
    assert(baseline.state == State::Ready && !baseline.cue && baseline.references == 12);
    for (int i = 0; i < 5; ++i) assert(!stroke(1, 20, 200, 130).cue);
    for (int i = 0; i < 3; ++i) assert(!stroke(1, 20, 210, 140).cue);
    auto late = stroke(1, 20, 210, 140);
    assert(late.cue && late.run == 210 && late.usualRun == 200);
    assert(late.square == 140 && late.usualSquare == 150);
    assert(stroke(1, 20, 200, 150).cue);
    assert(stroke(1, 20, 200, 150).cue);
    assert(stroke(1, 20, 200, 150).cue);
    assert(!stroke(1, 20, 200, 150).cue);
    assert(stroke(1, 25, 200, 150).state == State::Settle);
    assert(stroke(1, 20, 200, NAN).state == State::NoTiming);
    for (int i = 0; i < 4; ++i) assert(stroke(1, 20, 200, 150).state == State::Learning);
    assert(stroke(1, 20, 200, 150).state == State::Ready);
    for (int i = 0; i < 5; ++i) assert(stroke(2, 20, 200, 150).state == State::Learning);
    for (int i = 0; i < 200; ++i) stroke(2, 20, 200, 150);
    assert(stroke(2, 20, 200, 150).references == 40);
    h.reset();
    assert(stroke(2, 20, 200, 150).state == State::Learning);

    // S0063 at the inclusive threshold. Half-millisecond medians come from
    // pairs of sensor readings. A fourth late square must count at 196.5.
    h.reset();
    for (int i = 0; i < 20; ++i) stroke(3, 28, 190, 206.5f);
    assert(!stroke(3, 28, 200, 195).cue);
    assert(!stroke(3, 28, 250, 170.5f).cue);
    assert(!stroke(3, 28, 200, 200.5f).cue);
    assert(!stroke(3, 28, 200, 196.5f).cue);
    assert(stroke(3, 28, 190, 183).cue);
    h.gap();
    assert(!stroke(3, 28, 200, 180).cue);
}
