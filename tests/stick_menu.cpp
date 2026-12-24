// g++ -std=c++17 -Isrc tests/stick_menu.cpp -o /tmp/stick_menu && /tmp/stick_menu
#include "../stick/src/oar_commands.h"
#undef NDEBUG
#include <cassert>

using namespace oarmenu;

static constexpr void buttons() {
    Menu m;
    uint32_t now = 0;
    uint8_t hz = 30;
    auto click = [&]() { return m.updateA(now += 150, hz, true); };
    auto single = [&]() {
        auto before = m.selected;
        assert(click() == Menu::None);
        assert(m.updateA(now += Menu::doubleMs, hz, false) == Menu::None);
        assert(m.selected == before);
        assert(m.updateA(++now, hz, false) == Menu::None);
    };
    auto twice = [&]() {
        auto before = m.selected;
        assert(click() == Menu::None && m.selected == before);
        return click();
    };
    assert(m.clickB() == Menu::TogglePage);
    single();
    assert(!m.open);
    assert(twice() == Menu::None && m.open && m.selected == 1);
    assert(m.clickB() == Menu::None && m.selected == 1);
    single();
    assert(m.selected == 2);
    assert(twice() == Menu::ApplyRate && rates[m.selected] == 40 && !m.open);
    hz = 40;
    assert(twice() == Menu::None && m.selected == 2 && m.open);
    single();
    assert(m.selected == Menu::Power);
    assert(twice() == Menu::None && m.confirming);
    assert(m.clickB() == Menu::None && m.confirming);
    single();
    assert(!m.confirming && m.open && m.selected == Menu::Power);
    single();
    assert(m.selected == Menu::Back);
    assert(twice() == Menu::None && !m.open);
    now = UINT32_MAX - 200;
    hz = 20;
    assert(twice() == Menu::None && m.open && m.selected == 0);
    for (int i = 0; i < 5; ++i) single();
    assert(m.selected == 0);
    assert(click() == Menu::None);
    m.close();  // screen timeout
    assert(click() == Menu::None && !m.open);
    assert(m.clickB() == Menu::TogglePage);
    hz = 40;
    assert(twice() == Menu::None && m.open);
    single();
    assert(twice() == Menu::None && m.confirming);
    assert(twice() == Menu::Shutdown && !m.open);
}

static constexpr void calibration() {
    Menu m;
    uint32_t now = 0;
    Menu::Action cal = Menu::StartCal;
    auto click = [&]() { return m.updateA(now += 150, 40, true, cal); };
    auto twice = [&]() {
        assert(click() == Menu::None);
        return click();
    };
    auto single = [&]() {
        assert(click() == Menu::None);
        assert(m.updateA(now += Menu::doubleMs + 1, 40, false, cal) == Menu::None);
    };
    auto enter = [&]() {
        assert(twice() == Menu::None && m.open);
        single();
        assert(m.selected == Menu::Calibration);
    };

    enter();
    assert(twice() == Menu::StartCal && !m.open);
    cal = Menu::StopCal;
    enter();
    assert(twice() == Menu::StopCal && !m.open);
    cal = Menu::DeleteCal;
    enter();
    assert(twice() == Menu::None && m.confirming);
    single();
    assert(!m.confirming && m.open && m.selected == Menu::Calibration);
    assert(twice() == Menu::None && m.confirming);
    assert(twice() == Menu::DeleteCal && !m.confirming && m.open);
    cal = Menu::StartCal;
    assert(twice() == Menu::StartCal && !m.open);

    // A changed recording state must not turn a Start into a Stop or a
    // pending Delete into a fresh Start.
    enter();
    assert(click() == Menu::None);
    cal = Menu::StopCal;
    assert(click() == Menu::None && m.open);
    cal = Menu::DeleteCal;
    assert(twice() == Menu::None && m.confirming);
    cal = Menu::StartCal;
    assert(twice() == Menu::None && !m.confirming);
    cal = Menu::DeleteCal;
    assert(twice() == Menu::None && m.confirming);
    m.close();
    assert(!m.confirming && !m.open);
    enter();
    single();
    assert(m.selected == Menu::Power);
    assert(twice() == Menu::None && m.confirming);
    assert(twice() == Menu::Shutdown);
}

static constexpr void timing() {
    static_assert(rateIndex(0) == 0 && rateIndex(255) == 0);
    static_assert(interval(20) == 80 && interval(30) == 53 && interval(40) == 40);
    BroadcastClock timer;
    uint32_t now = UINT32_MAX - 500;
    timer.last = now;
    for (auto hz : rates) {
        int packets = 0;
        for (int i = 0; i < 1000; ++i) packets += timer.due(++now, hz);
        assert(packets == hz);
    }
    now += 60000;
    assert(timer.due(now, 40) && !timer.due(now, 40));
    assert(!timer.due(now + 24, 40) && timer.due(now + 25, 40));
}

static constexpr void unlink() {
    Menu m;
    uint32_t now = 0;
    bool linked = true;
    auto click = [&]() { return m.updateA(now += 100, 40, true, Menu::None, linked); };
    auto twice = [&]() { assert(click() == Menu::None); return click(); };
    auto single = [&]() {
        assert(click() == Menu::None);
        m.updateA(now += Menu::doubleMs + 1, 40, false, Menu::None, linked);
    };
    assert(twice() == Menu::None && m.open);
    single();
    assert(m.selected == Menu::Power);
    single();
    assert(m.selected == Menu::Unlink);
    assert(twice() == Menu::None && m.confirming);
    single();
    assert(!m.confirming && m.selected == Menu::Unlink);
    assert(twice() == Menu::None && m.confirming);
    assert(twice() == Menu::ForgetTab && !m.open);
    assert(twice() == Menu::None && m.open);
    single();
    single();
    assert(twice() == Menu::None && m.confirming);
    linked = false;
    assert(twice() == Menu::None && !m.open);
}

static constexpr void controls() {
    using namespace oarcmd;
    static_assert(canEnroll(false, true, true, true, false, 16, 35, 32));
    static_assert(!canEnroll(true, true, true, true, false, 16, 35, 32));
    static_assert(!canEnroll(false, false, true, true, false, 16, 35, 32));
    static_assert(!canEnroll(false, true, false, true, false, 16, 35, 32));
    static_assert(!canEnroll(false, true, true, false, false, 16, 35, 32));
    static_assert(!canEnroll(false, true, true, true, true, 16, 35, 32));
    static_assert(!canEnroll(false, true, true, true, false, 15, 35, 32));
    static_assert(!canEnroll(false, true, true, true, false, 16, 34, 32));
    static_assert(!canEnroll(false, true, true, true, false, 16, 35, 31));
    oarwire::Request q{Action::Rate, 42, 20, 5};
    for (uint8_t rate : rates) {
        q.hz = rate;
        assert(!check(q, 42, false, false, true, 25));
    }
    assert(check(q, 41, false, false, true, 25));
    q.hz = 21;
    assert(check(q, 42, false, false, true, 25));
    q.action = Action::Unlink;
    assert(check(q, 42, false, false, true, 25));
    q.action = Action::Shutdown;
    assert(check(q, 42, true, true, false, 25));
    assert(!check(q, 42, true, false, false, 25));
    RecorderHistory history;
    q.action = Action::Start;
    assert(check(q, 42, false, false, true, 25));
    assert(!check(q, 42, true, false, false, 25));
    assert(!history.seen(q));
    history.remember(q);
    q.action = Action::Stop;
    assert(!check(q, 42, true, true, false, 25));
    assert(!history.seen(q));
    history.remember(q);
    assert(history.seen(q));
    q.action = Action::Start;
    assert(history.seen(q));  // delayed retry cannot restart a stopped capture
    ++q.token;
    assert(!history.seen(q));
    q.action = Action::Update;
    assert(!check(q, 42, false, false, true, 25));
    assert(check(q, 42, true, false, true, 25));
    assert(check(q, 42, false, true, true, 25));
    assert(check(q, 42, false, false, false, 25));
    assert(check(q, 42, false, false, true, 24));
    assert(check(q, 42, false, false, true, 255));
    static_assert(chunkLength(0, 0, 2049) == 2048);
    static_assert(chunkLength(2048, 2048, 2049) == 1);
    static_assert(chunkLength(0, 2048, 2049) == 0);
    static_assert(chunkLength(2048, 0, 2049) == 0);
    static_assert(chunkLength(2049, 2049, 2049) == 0);
    static_assert(chunkLength(UINT32_MAX, UINT32_MAX, 2049) == 0);
}

// Also check all paths on compile-only cross-toolchains.
static constexpr bool runTests() {
    buttons();
    calibration();
    timing();
    unlink();
    controls();
    return true;
}

static_assert(runTests());
int main() { return runTests() ? 0 : 1; }
