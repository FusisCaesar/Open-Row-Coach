#pragma once

#include <stdint.h>
#include <string_view>

namespace session_sync {

// The Seconds stream starts with integer elapsed_s. A truncated line, a
// header or a tail that starts halfway through a row is not a duration.
constexpr unsigned elapsed(std::string_view header, std::string_view tail) {
    if (header.substr(0, 14) != "elapsed_s,utc," || tail.empty() || tail.back() != '\n') return 0;
    tail.remove_suffix(1);
    auto pos = tail.rfind('\n');
    if (pos == tail.npos) return 0;
    tail.remove_prefix(pos + 1);
    int columns = 0;
    for (char c : header) columns += c == ',';
    for (char c : tail) columns -= c == ',';
    if (columns != 0) return 0;
    unsigned seconds = 0;
    for (char c : tail) {
        if (c == ',') return seconds;
        if (c < '0' || c > '9' || seconds > 10000000) return 0;
        seconds = seconds * 10 + (c - '0');
    }
    return 0;
}

// The server uses S0001[_label]-u<owner>. Compare only owned uploads,
// never the demo or another rower's shared recording.
constexpr int sessionNumber(std::string_view id) {
    if (id.size() < 5 || id[0] != 'S') return -1;
    int number = 0;
    for (int i = 1; i <= 4; i++) {
        if (id[i] < '0' || id[i] > '9') return -1;
        number = number * 10 + id[i] - '0';
    }
    if (id.size() == 5 || id[5] == '_') return number;
    if (id.size() <= 7 || id.substr(5, 2) != "-u") return -1;
    for (char c : id.substr(7)) if (c < '0' || c > '9') return -1;
    return number;
}

enum class Match { Missing, Conflict, Uploaded };
struct Check {
    int16_t number;
    uint32_t started;
    Match match;

    constexpr void compare(int other, uint32_t utc) {
        if (number != other || match == Match::Uploaded) return;
        // A card format or deleting the last recording can reuse a number.
        // Never silently overwrite another outing during a bulk upload.
        match = started && started == utc ? Match::Uploaded : Match::Conflict;
    }
};

}  // namespace session_sync
