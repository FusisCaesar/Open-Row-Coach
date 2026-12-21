// Compile with C++17 -fsyntax-only. No display, radio or live account needed.
#include "../src/startup_flow.h"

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
