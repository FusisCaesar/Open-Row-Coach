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

static_assert(stravaState("idle") == StravaState::Idle && stravaState("bad") == StravaState::Unknown);
static_assert(inProgress(stravaState("queued")) && inProgress(stravaState("processing")));
static_assert(!inProgress(stravaState("uploaded")) && !inProgress(stravaState("review")));
static_assert(sizeof(StravaQueue) == 1092, "retain the existing NVS queue layout");

constexpr bool historyMatch() {
    StravaSession local{54, 12345};
    if (!local.canSend(true) || local.canSend(false)) return false;  // private SD staging
    local.compare("S0053-u83", 12345, StravaState::Uploaded, "other session");
    if (local.state != StravaState::Idle || local.id[0]) return false;
    local.compare("S0054-u83", 12344, StravaState::Uploaded, "reused number");
    if (local.state != StravaState::Conflict || local.canSend(true) || local.id[0]) return false;
    local.compare("S0054_Morning_row-u83", 12345, StravaState::Uploaded, "sent from web");
    local.compare("S0054_old-u83", 0, StravaState::Error, "ignore");
    if (local.state != StravaState::Uploaded || local.canSend(true) ||
        std::string_view(local.id) != "S0054_Morning_row-u83" || std::string_view(local.message) != "sent from web")
        return false;
    local.compare("S0054_duplicate-u83", 12345, StravaState::Idle, "");
    if (local.state != StravaState::Conflict || local.canSend(true)) return false;
    StravaSession noClock{54, 0};
    noClock.compare("S0054-u83", 0, StravaState::Uploaded, "");
    if (noClock.state != StravaState::Conflict || noClock.canSend(true)) return false;
    StravaSession bad{54, 12345};
    bad.compare("S0054_\"bad-u83", 12345, StravaState::Idle, "");
    return bad.state == StravaState::Conflict && !bad.canSend(true);
}
static_assert(historyMatch());

constexpr bool manualGate(StravaState state) {
    StravaSession local{54, 12345};
    local.compare("S0054-u83", 12345, state, "");
    return local.canSend(false);  // server already owns the recording; no card upload needed
}
static_assert(manualGate(StravaState::Idle) && manualGate(StravaState::Error));
static_assert(!manualGate(StravaState::Queued) && !manualGate(StravaState::Processing) &&
              !manualGate(StravaState::Review) && !manualGate(StravaState::Uploaded));

constexpr Intent first{7, "0123456789abcdef0123456789abcdef"};
constexpr Intent second{7, "1023456789abcdef0123456789abcdef"};
constexpr auto linkId = "abcdef0123456789abcdef0123456789";
static_assert(validId(first.recording));
static_assert(!validId("0123456789ABCDEF0123456789abcdef"));
static_assert(!validId("0123456789abcdef0123456789abcde"));
static_assert(!validId("0123456789abcdef0123456789abcdef0"));
static_assert(!validId("0123456789abcdef0123456789abcdeg"));

constexpr bool offlineQueue() {
    StravaQueue local{"me@example.org", "https://example.org", "abcdef0123456789abcdef0123456789"};
    if (local.canSend(linkId, true, false) || local.append(1, first, 7)) return false;  // another tablet enabled
    local.enabled = 1;
    if (local.append(1, first, 8) || local.append(1, {}, 7)) return false;  // account switched or no intent
    if (!local.append(1, first, 7) || !local.append(1, first, 7) || local.count != 1) return false;
    if (!local.append(2, second, 7) || local.count != 2) return false;

    auto reboot = local;
    if (!reboot.validFor("me@example.org", "https://example.org") ||
        reboot.validFor("other@example.org", "https://example.org") ||
        reboot.validFor("me@example.org", "https://other.org")) return false;
    if (!reboot.canSend(linkId, true, false) || reboot.canSend(linkId, true, true) ||
        reboot.canSend(linkId, false, false) || reboot.canSend("", true, false) ||
        reboot.canSend(second.recording, true, false)) return false;
    reboot.enabled = 0;
    if (reboot.canSend(linkId, true, false) || reboot.nextReady(0) >= 0) return false;
    reboot.enabled = 1;
    reboot.items[0].conflict = 1;
    if (reboot.nextReady(0) != 1 || reboot.nextReady(2) != 1) return false;
    reboot.remove(1);  // second confirmed while the first is still offline
    if (reboot.count != 1 || std::string_view(reboot.items[0].recording) != first.recording) return false;
    if (reboot.nextReady(0) != -1) return false;
    reboot.items[0].conflict = 0;
    if (reboot.nextReady(0) != 0) return false;
    reboot.remove(0);
    if (reboot.count != 0) return false;
    reboot.count = StravaQueue::capacity;
    return !reboot.append(3, first, 7) && !reboot.validFor("me@example.org", "https://example.org");
}
static_assert(offlineQueue());
static_assert(!StravaQueue{"me", "http://example.org", "abcdef0123456789abcdef0123456789", 1}
                   .validFor("me", "http://example.org"));

constexpr auto info = "key,value\nbuild,hardware\nstrava_recording,0123456789abcdef0123456789abcdef\ncompiled,abc\n";
static_assert(matchesRecording(info, first.recording));
static_assert(!matchesRecording(info, second.recording));
static_assert(!matchesRecording("key,value\nbuild,hardware\ncompiled,abc\n", first.recording));
static_assert(!matchesRecording("key,value\nbuild,simulation\nstrava_recording,0123456789abcdef0123456789abcdef\n",
                                first.recording));

constexpr bool historicalRecording() {
    auto staging = second;
    if (!manualRecording("key,value\nbuild,hardware\ncompiled,abc\n", staging.recording) ||
        std::string_view(staging.recording) != second.recording) return false;
    if (!manualRecording(info, staging.recording) || std::string_view(staging.recording) != first.recording)
        return false;
    return !manualRecording("key,value\nbuild,simulation\ncompiled,abc\n", staging.recording) &&
           !manualRecording("key,value\nbuild,hardware\nstrava_recording,invalid\n", staging.recording) &&
           !manualRecording("key,value\nbuild,hardware\nstrava_recording,0123456789abcdef0123456789abcdef",
                            staging.recording);
}
static_assert(historicalRecording());

constexpr bool files() {
    RecordingFiles set{};
    if (!set.add("S0001_test_race_info.csv", 1) || set.complete()) return false;
    if (set.add("S0001_test_race_info.csv", 1) || set.add("S0001_imu.csv", 1) ||
        set.add("S0002_test_race_imu.csv", 1) || set.add("S0001_test_race_extra.csv", 1)) return false;
    return set.add("S0001_test_race_imu.csv", 1) && set.add("S0001_test_race_laps.csv", 1) &&
           set.add("S0001_test_race_seconds.csv", 1) && set.add("S0001_test_race_strokes.csv", 1) &&
           set.complete();
}
static_assert(files());
