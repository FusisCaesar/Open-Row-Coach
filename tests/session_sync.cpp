// Compile with C++17 -fsyntax-only. No SD card or account required.
#include "../src/recordings.h"
#include "../src/session_sync.h"

using namespace session_sync;

constexpr auto header = "elapsed_s,utc,lat";
static_assert(elapsed(header, "head\n29,,1.0\n") == 29);
static_assert(elapsed(header, "28,,2\n30,2026-12-18T10:00:00Z,3\r\n") == 30);
static_assert(!elapsed(header, "head\n29,,1.0"));
static_assert(!elapsed(header, "head\n1,\n"));
static_assert(!elapsed(header, "head\n1x,,2\n"));
static_assert(!elapsed(header, "12,,2\n"));
static_assert(!elapsed(header, "elapsed_s,utc,lat\n"));
static_assert(!elapsed("lap,elapsed_s,time", "head\n4,155,5\n"));

constexpr bool eligible(float seconds, bool ambiguous = false) {
    recordings::Info info{};
    info.durationS = seconds;
    info.ambiguous = ambiguous;
    return info.shortSession();
}
static_assert(eligible(1) && eligible(29.99f));
static_assert(!eligible(0) && !eligible(-1) && !eligible(30) && !eligible(2000));
static_assert(!eligible(12, true));

static_assert(sessionNumber("S0054") == 54);
static_assert(sessionNumber("S0054-u83") == 54);
static_assert(sessionNumber("S0054_Morning_row-u83") == 54);
static_assert(sessionNumber("S00540-u83") == -1 && sessionNumber("S0054-unknown") == -1);
static_assert(sessionNumber("S005x") == -1 && sessionNumber("") == -1);

constexpr bool compare() {
    Check local{54, 12345, Match::Missing};
    local.compare(53, 12345);
    if (local.match != Match::Missing) return false;
    local.compare(54, 9999);
    if (local.match != Match::Conflict) return false;
    local.compare(54, 12345);
    local.compare(54, 0);
    if (local.match != Match::Uploaded) return false;
    Check noClock{54, 0, Match::Missing};
    noClock.compare(54, 0);
    return noClock.match == Match::Conflict;
}
static_assert(compare());
