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

enum class StravaState : uint8_t { Unknown, Idle, Queued, Processing, Uploaded, Error, Review, Conflict };

constexpr StravaState stravaState(std::string_view value) {
    if (value == "idle") return StravaState::Idle;
    if (value == "queued") return StravaState::Queued;
    if (value == "processing") return StravaState::Processing;
    if (value == "uploaded") return StravaState::Uploaded;
    if (value == "error") return StravaState::Error;
    if (value == "review") return StravaState::Review;
    return StravaState::Unknown;
}

constexpr bool inProgress(StravaState state) {
    return state == StravaState::Queued || state == StravaState::Processing;
}

// Do not guess between two owned recordings with the same number and
// timestamp. Different labels are otherwise harmless (e.g. renamed on SD).
struct StravaSession {
    int number;
    uint32_t started;
    StravaState state = StravaState::Idle;
    char id[144]{};
    char message[96]{};

    constexpr void compare(std::string_view sid, uint32_t utc, StravaState remote, std::string_view text) {
        if (sessionNumber(sid) != number) return;
        if (!started || started != utc) {
            if (!id[0]) state = StravaState::Conflict;
            return;
        }
        if (id[0] || sid.size() >= sizeof(id)) {
            state = StravaState::Conflict;
            message[0] = '\0';
            return;
        }
        for (size_t i = 0; i < sid.size(); ++i) {
            char c = sid[i];
            if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
                c != '_' && c != '-' && c != '.') {
                state = StravaState::Conflict;
                return;
            }
            id[i] = c;
        }
        state = remote;
        for (size_t i = 0; i < text.size() && i + 1 < sizeof(message); ++i) message[i] = text[i];
    }

    constexpr bool canSend(bool uploadable) const {
        return (state == StravaState::Idle || state == StravaState::Error) &&
               (id[0] || (started && uploadable));
    }
};

constexpr bool validId(std::string_view id) {
    if (id.size() != 32) return false;
    for (char c : id)
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return false;
    return true;
}

// An intent lives only from Start to the logger's End acknowledgement.
// Changing account, server, link or consent invalidates its generation.
struct Intent {
    uint32_t generation;
    char recording[33];
};

struct Pending {
    int16_t number = 0;
    char recording[33]{};
    uint8_t conflict = 0;
};

// One device-local NVS record. Never reconstruct this from a card scan or
// from a server's enabled flag (another tablet may have enabled that link).
struct StravaQueue {
    static constexpr unsigned capacity = 24;
    char email[96]{};
    char server[96]{};
    char link[33]{};
    uint8_t enabled = 0;
    uint8_t count = 0;
    Pending items[capacity]{};

    // Compare bounded NVS fields without assuming a terminator is present.
    static constexpr bool matches(const char (&field)[96], std::string_view value) {
        if (value.empty() || value.size() >= sizeof(field)) return false;
        for (size_t i = 0; i < value.size(); ++i)
            if (field[i] != value[i]) return false;
        return field[value.size()] == '\0';
    }

    constexpr bool validFor(std::string_view account, std::string_view url) const {
        if (!matches(email, account) || !matches(server, url) || link[32] || !validId(link) ||
            url.substr(0, 8) != "https://" ||
            enabled > 1 || count > capacity) return false;
        for (unsigned i = 0; i < count; ++i) {
            const auto& p = items[i];
            if (p.number < 1 || p.number > 9999 || p.recording[32] || !validId(p.recording) ||
                p.conflict > 1) return false;
        }
        return true;
    }

    constexpr bool canSend(std::string_view currentLink, bool remoteEnabled, bool known) const {
        return enabled && remoteEnabled && !known && validId(currentLink) && currentLink == link;
    }

    constexpr int nextReady(unsigned start) const {
        if (!enabled) return -1;
        for (unsigned i = 0; i < count; ++i) {
            unsigned index = (start + i) % count;
            if (!items[index].conflict) return (int)index;
        }
        return -1;
    }

    constexpr bool append(int number, const Intent& intent, uint32_t generation) {
        if (!enabled || generation != intent.generation || !validId(intent.recording) ||
            number < 1 || number > 9999) return false;
        for (unsigned i = 0; i < count; ++i)
            if (std::string_view(items[i].recording) == intent.recording) return true;
        if (count == capacity) return false;
        auto& p = items[count++];
        p.number = (int16_t)number;
        for (unsigned i = 0; i < sizeof(p.recording); ++i) p.recording[i] = intent.recording[i];
        return true;
    }

    constexpr void remove(unsigned index) {
        if (index >= count) return;
        for (unsigned i = index + 1; i < count; ++i) items[i - 1] = items[i];
        items[--count] = {};
    }
};

// The logger emits these first two rows before any user-supplied values.
constexpr bool matchesRecording(std::string_view info, std::string_view recording) {
    constexpr std::string_view prefix = "key,value\nbuild,hardware\nstrava_recording,";
    return validId(recording) && info.substr(0, prefix.size()) == prefix &&
           info.substr(prefix.size(), 32) == recording && info.substr(prefix.size() + 32, 1) == "\n";
}

// Older hardware recordings have no intent. Only generate a staging ID in
// that case; never replace a malformed or truncated intent with a new one.
constexpr bool manualRecording(std::string_view info, char (&recording)[33]) {
    constexpr std::string_view prefix = "key,value\nbuild,hardware\n";
    constexpr std::string_view key = "strava_recording,";
    if (info.substr(0, prefix.size()) != prefix || !validId(recording)) return false;
    info.remove_prefix(prefix.size());
    auto pos = info.find(key);
    if (pos == info.npos) return true;
    if (pos && info[pos - 1] != '\n') return false;
    info.remove_prefix(pos + key.size());
    if (!validId(info.substr(0, info.find('\n'))) || info.size() < 33) return false;
    for (size_t i = 0; i < 32; ++i) recording[i] = info[i];
    return true;
}

// Reject mixed labels, unknown streams and duplicate files before sending
// even a single chunk. A card swap or format can reuse a session number.
struct RecordingFiles {
    std::string_view prefix;
    unsigned streams = 0;

    constexpr bool add(std::string_view name, int number) {
        auto sep = name.rfind('_');
        if (sep == name.npos || sep < 5 || sep > 30 || sessionNumber(name) != number) return false;
        auto stem = name.substr(0, sep);
        if (!prefix.empty() && stem != prefix) return false;
        for (char c : stem)
            if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
                c != '_' && c != '-') return false;
        prefix = stem;
        constexpr std::string_view allowed[] = {"info.csv", "imu.csv", "seconds.csv", "laps.csv",
                                                "strokes.csv", "oars.csv", "oarlive.csv"};
        unsigned bit = 1;
        for (auto stream : allowed) {
            if (name.substr(sep + 1) == stream) {
                if (streams & bit) return false;
                streams |= bit;
                return true;
            }
            bit <<= 1;
        }
        return false;
    }

    constexpr bool complete() const { return (streams & 31) == 31; }
};

}  // namespace session_sync
