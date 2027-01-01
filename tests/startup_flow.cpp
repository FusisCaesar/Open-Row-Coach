// Compile with C++17 -fsyntax-only. No display, radio or live account needed.
#include "../src/startup_flow.h"
#include "../src/oar_setup.h"

using namespace startup;

constexpr bool firstBoot() {
    Flow f;
    if (f.page != Page::Splash) return false;
    f.begin(100, false, true);  // stale name mustn't bypass sign-in
    if (f.page != Page::Intro) return false;
    f.wifi();
    if (f.page != Page::Wifi) return false;
    f.connected();
    f.waiting = true;
    f.completed(false, false, false);
    if (f.waiting || f.page != Page::Email) return false;
    f.completed(true, false, false);
    if (f.page != Page::Code) return false;
    f.wifi(f.page);  // network dropped while checking email
    f.connected();
    f.completed(false, false, false);
    if (f.page != Page::Code) return false;
    f.completed(true, false, false);  // resend
    if (f.page != Page::Code) return false;
    f.completed(true, true, false);
    return f.page == Page::Name;
}

constexpr bool returningOwner() {
    Flow f;
    f.begin(0, true, false);
    if (f.page != Page::Name) return false;
    f.begin(0xfffffff0u, true, true);
    if (f.page != Page::Welcome || f.autoStart(false, false)) return false;
    if (!f.autoStart(true, false) || f.autoStart(true, true)) return false;
    if (f.secondsLeft(100) != 10 || f.secondsLeft(9983) != 1 || f.secondsLeft(9984) != 0) return false;
    f.interacted = true;
    return !f.autoStart(true, false);
}

constexpr bool existingProfile() {
    Flow f;
    f.begin(0, false, false);
    f.completed(true, true, true);
    return f.page == Page::Welcome && !f.autoStart(true, false);
}

static_assert(firstBoot() && returningOwner() && existingProfile());
constexpr bool sessionRecovery() {
    Flow f;
    f.begin(0, true, true);
    if (!f.autoCheck(true, false) || f.autoCheck(false, false)) return false;
    if (f.autoCheck(true, true)) return false;  // radio reset: no automatic retry
    f.wifi(Page::Sessions);                    // a manual retry can still complete
    f.connected();
    return f.page == Page::Sessions && !f.autoCheck(true, false);
}
static_assert(sessionRecovery());

constexpr bool advancedOnly() {
    Flow f;
    f.begin(50, true, true);
    if (f.offerOars(false) || !f.offerOars(true)) return false;
    f.page = Page::Oars;
    if (f.offerOars(true) || f.autoStart(true, false)) return false;
    if (!f.autoCheck(true, false) || f.autoCheck(true, true) || f.autoCheck(false, false)) return false;
    oarsetup::AutoContinue timer{true, 0xfffffff0u};
    return timer.secondsLeft(0) == 8 && timer.secondsLeft(7983) == 1 && !timer.secondsLeft(7984);
}
static_assert(advancedOnly());

constexpr bool sensorOverview() {
    oars::View v{};
    if (oarsetup::List(v).count) return false;
    v.seat[0].paired = v.seat[0].online = true;
    v.seat[0].id = 1;
    auto& s = v.seat[3];
    s.sculling = s.paired = s.online = true;
    s.id = 2;  // combined seat must not be counted again
    s.port.paired = s.port.online = s.starboard.paired = true;
    s.port.id = 2;
    s.starboard.id = 3;
    oarsetup::List list(v);
    return list.count == 3 && list.active == 2 && !list.find(0) &&
           list.find(1)->side == oars::Side::Single && list.find(2)->sensor == &s.port &&
           list.find(3)->seat == 3 && !list.find(3)->sensor->online &&
           &oarsetup::position(oars::BOATS[4], false, 6).sensor(v) == &s.port &&
           &oarsetup::position(oars::BOATS[4], false, 7).sensor(v) == &s.starboard;
}
static_assert(sensorOverview());

constexpr bool clubBoats() {
    using namespace oars;
    using namespace oarsetup;
    int sculls = 0, sweep = 0;
    for (int i = 1; i < BOAT_COUNT; ++i) {
        const Boat& b = BOATS[i];
        if (b.sculling) ++sculls; else ++sweep;
        if (!b.seats || b.seats > MAX_SEATS || b.layout() < 1 || b.layout() > 8) return false;
        if (b.positions() > MAX_SENSORS && !(b.seats == 5 && b.sculling)) return false;
        for (int j = 0; j < b.positions(); ++j) {
            auto pos = position(b, false, j);
            auto flipped = position(b, true, j);
            if (!b.accepts(pos.seat, pos.side) || b.accepts(b.seats, pos.side)) return false;
            if (b.sculling) {
                if (pos.seat != j/2 || pos.side != (j%2 ? Side::Starboard : Side::Port) ||
                    pos.blade != pos.side || flipped.blade != pos.blade) return false;
            } else if (pos.seat != j || pos.side != Side::Single || flipped.side != Side::Single ||
                       pos.blade != (j%2 ? Side::Port : Side::Starboard) || flipped.blade == pos.blade) return false;
        }
    }
    return sculls == 13 && sweep == 7;
}
static_assert(clubBoats());

constexpr bool crewSeatTargets() {
    using namespace oarsetup;
    for (const auto& boat : oars::BOATS) {
        if (!boat.seats) continue;
        const auto hull = setupHull(boat.seats);
        if (hull.y - hull.halfLength < 38 || hull.y + hull.halfLength >= 564) return false;
        for (int i = 0; i < boat.seats; ++i) {
            const int y = seatY(boat.seats, i);
            // The whole number must fit inside both rails, even at the bow of an eight.
            for (int dy : {-18, 18})
                if (hull.halfWidthAt(y+dy-hull.y) < 16) return false;
            if (seatAt(boat.seats, HULL, y) != i ||
                seatAt(boat.seats, HULL-30, y-24) != i ||
                seatAt(boat.seats, HULL+30, y+24) != i) return false;
            // The adjacent oar cards and the cox must not open an editor.
            if (seatAt(boat.seats, 727, y) >= 0 || seatAt(boat.seats, 916, y) >= 0) return false;
        }
        if (seatAt(boat.seats, HULL, 20) >= 0) return false;
        if (boat.cox && (seatAt(boat.seats, HULL, COX_Y-9) >= 0 ||
                         hull.halfWidthAt(COX_Y+9-hull.y) < 12)) return false;
    }
    return seatAt(8, HULL, seatY(8, 0)+26) == 0 && seatAt(8, HULL, seatY(8, 0)+27) == 1;
}
static_assert(crewSeatTargets());

constexpr bool lidColors() {
    using namespace oarsetup;
    oars::SensorView s{};
    if (sideColor(lidSide(s), 17) != 17) return false;
    s.lid[0] = '3';
    s.lid[1] = 'P';
    s.online = true;
    if (sideColor(lidSide(s), 0) != PORT_RED) return false;
    s.online = false;
    if (sideColor(lidSide(s), 0) != PORT_RED) return false;
    s.lid[1] = 'S';
    return sideColor(lidSide(s), 0) == STARBOARD_GREEN && PORT_RED != STARBOARD_GREEN;
}
static_assert(lidColors());

// The Strava setup page comes after sessions and can return through Wi-Fi without an automatic retry.
constexpr bool stravaReturn() {
    Flow f;
    f.begin(0, true, true);
    f.completed(true, true, true);
    f.page = Page::Strava;
    if (f.autoCheck(true, false)) return false;
    f.wifi(Page::Strava);
    f.connected();
    return f.page == Page::Strava && !f.autoCheck(true, false);
}
static_assert(stravaReturn());
static_assert(validEmail("alex+club@example.org"));
static_assert(!validEmail("") && !validEmail("@example.org") && !validEmail("a@b"));
static_assert(!validEmail("alex@@club.org") && !validEmail("alex@club.") && !validEmail("a b@club.org"));

constexpr bool beforeSessions() {
    Flow f;
    f.begin(0, true, true);
    f.interacted = true;
    f.updates(0xfffffff0u);
    return f.page == Page::Updates && !f.interacted && f.secondsLeft(0) == 5 &&
           f.secondsLeft(4983) == 1 && !f.secondsLeft(4984) &&
           f.autoCheck(true, false) && !f.autoCheck(true, true) && !f.offerOars(true);
}
static_assert(beforeSessions());

constexpr bool startupNavigation() {
    Flow f;
    f.updates(100);
    if (f.advanceUpdates(5099, false) || f.advanceUpdates(5100, true) ||
        !f.advanceUpdates(5100, false)) return false;
    f.requestReview(Review::Tablet);
    if (f.advanceUpdates(5101, false) || f.review != Review::Tablet) return false;
    f.requestReview(Review::Sensors);
    if (f.review != Review::Sensors || f.advanceUpdates(9000, false)) return false;
    f.leaveUpdates();
    if (f.review != Review::None) return false;
    f.page = Page::Sessions;
    f.home();
    return f.page == Page::Done && f.homeRequested;
}
static_assert(startupNavigation());

// Coordinates below the 56 px header. Both full cards are actionable, including the subtitle.
static_assert(modeAt(84, 204) == ModeChoice::Standard);
static_assert(modeAt(623, 337) == ModeChoice::Standard);
static_assert(modeAt(656, 204) == ModeChoice::Advanced);
static_assert(modeAt(1195, 337) == ModeChoice::Advanced);
static_assert(modeAt(640, 275) == ModeChoice::None);
static_assert(modeAt(350, 203) == ModeChoice::None);
static_assert(modeAt(920, 338) == ModeChoice::None);

static_assert(updateButtonAt(28, 470) == 0 && updateButtonAt(419, 545) == 0);
static_assert(updateButtonAt(444, 470) == 1 && updateButtonAt(835, 545) == 1);
static_assert(updateButtonAt(860, 470) == 2 && updateButtonAt(1251, 545) == 2);
static_assert(updateButtonAt(420, 500) == -1 && updateButtonAt(840, 500) == -1);
static_assert(updateButtonAt(640, 469) == -1 && updateButtonAt(640, 546) == -1);
