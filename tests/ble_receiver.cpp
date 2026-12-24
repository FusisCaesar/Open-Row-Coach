// Compile-only tests: c++ -std=c++17 -fsyntax-only tests/ble_receiver.cpp
#include "../src/ble_receiver.h"
#include "../src/oar_wire.h"
#include "../src/oar_protocol.h"

#include <cstdlib>

using namespace receiver;

// A failed check cannot be evaluated in a constant expression, even in release builds.
constexpr void check(bool ok) {
    if (!ok) std::abort();
}

constexpr bool discovery() {
    Search search{};
    for (unsigned i = 0; i < 5; ++i) search.want[i] = "Pulse"[i];
    const uint8_t service[] = {3, 0x03, 0x0d, 0x18};
    const uint8_t response[] = {6, 0x09, 'P', 'u', 'l', 's', 'e'};
    const uint8_t malformed[] = {8, 0x03, 0x0d, 0x18};
    uint8_t addr[6]{};
    search.observe(addr, 0, -50, malformed, sizeof(malformed));
    check(!search.count);
    search.observe(addr, 0, -50, service, sizeof(service));
    search.observe(addr, 1, -20, response, sizeof(response));
    check(!search.best.hr);  // different address type
    search.observe(addr, 0, -51, response, sizeof(response));
    check(search.best.hr && search.best.rssi == -50);
    for (unsigned i = 1; i <= 64; ++i) {
        addr[0] = (uint8_t)i;
        search.observe(addr, 0, -30, response, sizeof(response));
        check(search.count <= Search::LIMIT);
    }
    check(search.best.rssi == -50 && search.count == Search::LIMIT);
    const uint8_t appearance[] = {3, 0x19, 0x40, 0x03};
    search.observe(addr, 0, -31, appearance, sizeof(appearance));
    check(search.best.rssi == -30 && search.best.addr[0] == addr[0]);
    Search pairing{};
    pairing.observe(addr, 1, -71, service, sizeof(service));
    return pairing.best.hr && !pairing.best.name[0];  // unnamed straps
}

constexpr bool dropout(uint32_t t, uint32_t heap) {
    Watchdog w{};
    check(w.check(t - 2000, 98000, 0, 50, 300) == Action::None);
    check(w.check(t - 1000, 61000, 0, 50, 300) == Action::LowHeap);
    check(w.check(t, heap, 0, 0, 0) == Action::None);
    // All seats and HR go quiet. Unrelated advertisers must not hide it.
    check(w.check(t + 3000, heap, 20, 3000, 3000) == Action::CrewLost);
    check(w.check(t + 5000, 98000, 20, 5000, 5000) == Action::None);
    check(w.check(t + 7000, 98000, 20, 7000, 7000) == Action::ResetHost);
    check(w.check(t + 8000, 98000, 20, 8000, 8000) == Action::None);
    check(w.check(t + 9000, 98000, 20, 30, 50) == Action::None);
    check(w.check(t + 13000, 98000, 20, 4000, 4000) == Action::CrewLost);
    return w.check(t + 18000, 98000, 20, 9000, 9000) == Action::None;
}

constexpr bool recovery() {
    Watchdog w{};
    check(w.check(5000, 100000, 5000, UINT32_MAX, UINT32_MAX) == Action::Quiet);
    check(w.check(6000, 100000, 0, 0, 0) == Action::None);
    check(w.check(10000, 100000, 0, 0, 4000) == Action::None);  // HR only
    check(w.check(11000, 100000, 0, 5000, 0) == Action::None);  // oars only
    check(w.check(12000, 100000, 0, 0, 0) == Action::None);
    check(w.check(15000, 100000, 3000, 3000, 3000) == Action::CrewLost);
    check(w.check(19000, 100000, 0, 0, 0) == Action::None);  // recovered
    w.suspend(20000);
    return w.check(40000, 100000, 0, 21000, 21000) == Action::None;
}

static_assert(discovery());
static_assert(recovery());
static_assert(age(100, 0) == UINT32_MAX);  // never heard, even right after boot
static_assert(age(100, 101) == 0);
static_assert(age(100, UINT32_MAX - 50) == 151);
static_assert(!cancelConnect(849, true, false));
static_assert(cancelConnect(850, true, false));
static_assert(!cancelConnect(850, false, false));
static_assert(cancelConnect(6000, false, false));
static_assert(cancelConnect(1, false, true));
// Last packet time and heap minimum from S0047–S0050.
static_assert(dropout(1796351, 39976));
static_assert(dropout(310201, 39864));
static_assert(dropout(357900, 39928));
static_assert(dropout(230821, 39504));
static_assert(dropout(UINT32_MAX - 4000, 40000));

constexpr bool controlReply() {
    using namespace oarwire;
    Request req{oarwire::Action::Status, 0x4be3, 0, 1234};
    Reply r{};
    r.id = req.id;
    r.token = req.token;
    r.hardware = 0x102030405060ULL;
    check(matches(req, r, 0));  // first authenticated read after approval
    check(matches(req, r, r.hardware));
    check(!matches(req, r, 0x223344556677ULL));  // same short ID, different device
    ++r.token;
    check(!matches(req, r, r.hardware));
    --r.token;
    ++r.id;
    check(!matches(req, r, r.hardware));
    --r.id;
    r.version[23] = 'x';
    return !matches(req, r, r.hardware);
}
static_assert(controlReply());
static_assert(!(oarproto::FLAG_CONTROL & (oarproto::FLAG_BUTTON | oarproto::FLAG_ZEROED |
    oarproto::FLAG_STROKE | oarproto::FLAG_BLADE | oarproto::FLAG_AUTO_ZERO)));
