#pragma once

#include <string_view>
#include <climits>

namespace ota {

struct Semver {
    int major = 0;
    int minor = 0;
    int patch = 0;
    bool valid = false;
};

constexpr Semver parseVersion(std::string_view s) {
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.remove_prefix(1);
    int parts[3] = {0, 0, 0};
    int idx = 0;
    bool haveDigit = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            if (parts[idx] > (INT_MAX - (c - '0')) / 10) return {};
            parts[idx] = parts[idx] * 10 + (c - '0');
            haveDigit = true;
        } else if (c == '.' && idx < 2 && haveDigit) {
            idx++;
            haveDigit = false;
        } else if ((c == '-' || c == '+') && haveDigit) {
            break;
        } else {
            return {};
        }
    }
    if (!haveDigit || idx < 1) return {};
    return {parts[0], parts[1], parts[2], true};
}

constexpr bool validManifest(std::string_view version, std::string_view digest, double size, size_t capacity) {
    if (version.size() >= 24 || !parseVersion(version).valid || digest.size() != 64 ||
        !(size >= 32 && size <= capacity) || size != static_cast<size_t>(size)) return false;
    for (char c : digest)
        if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f') && !(c >= 'A' && c <= 'F')) return false;
    return true;
}

constexpr bool canWrite(bool recording, int battery) {
    return !recording && (battery == -2 || (battery >= 20 && battery <= 100));
}

constexpr bool completeDownload(int code, size_t received, size_t expected) {
    return code == 200 && expected && received == expected;
}

constexpr bool isNewer(std::string_view remote, std::string_view current) {
    Semver r = parseVersion(remote);
    if (!r.valid) return false;
    Semver c = parseVersion(current);
    if (!c.valid) return true;
    if (r.major != c.major) return r.major > c.major;
    if (r.minor != c.minor) return r.minor > c.minor;
    return r.patch > c.patch;
}

}  // namespace ota
