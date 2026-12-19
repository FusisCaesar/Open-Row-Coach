#pragma once

#include <string_view>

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
