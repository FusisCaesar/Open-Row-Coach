#pragma once

#include <stddef.h>
#include <stdint.h>

// No Arduino dependencies: the timing policy and raw advertisement parser can
// be exercised with recorded dropout timings without a radio.
namespace receiver {

constexpr uint32_t age(uint32_t now, uint32_t stamp) {
    // A callback can publish its timestamp just after we sample the clock.
    if (!stamp) return UINT32_MAX;
    return stamp - now < 1000 ? 0 : now - stamp;
}

constexpr bool cancelConnect(uint32_t elapsed, bool sharedScan, bool paused) {
    return paused || elapsed >= (sharedScan ? 850u : 6000u);
}

enum class Action { None, LowHeap, Quiet, CrewLost, ResetHost };

struct Watchdog {
    // Only escalate after actually receiving a crew AND a live HR stream.
    // An empty boathouse, a single flat stick or a Wi-Fi pause is not a fault.
    bool armed = false, refreshed = false, low = false;
    uint32_t lastRefresh = 0, lastReset = 0;

    constexpr void suspend(uint32_t now) {
        armed = refreshed = false;
        lastRefresh = now;
    }

    constexpr Action check(uint32_t now, uint32_t heap, uint32_t advertAge, uint32_t crewAge, uint32_t hrAge) {
        if (crewAge < 1500 && hrAge < 3000) {
            armed = true;
            refreshed = false;
        }
        if (heap > 72 * 1024) low = false;
        if (!low && heap < 60 * 1024) {
            low = true;  // once per pressure episode, not a restart loop
            lastRefresh = now;
            return Action::LowHeap;
        }
        if (armed && crewAge >= 3000 && hrAge >= 3000) {
            if (!refreshed) {
                refreshed = true;
                lastRefresh = now;
                return Action::CrewLost;
            }
            if (now - lastRefresh >= 4000 && (!lastReset || now - lastReset >= 60000)) {
                lastReset = now;
                suspend(now);
                return Action::ResetHost;
            }
        } else {
            refreshed = false;
            if (crewAge > 10000 || hrAge > 10000) armed = false;
        }
        if ((!refreshed || (lastReset && now - lastReset < 60000)) &&
            advertAge >= 3000 && now - lastRefresh >= 3000) {
            lastRefresh = now;
            return Action::Quiet;
        }
        return Action::None;
    }
};

// Active discovery delivers the service and name in separate packets. Keep
// only a fixed window for joining them, never a list of everyone we pass.
struct Candidate {
    uint8_t addr[6]{};
    uint8_t type = 0;
    bool hr = false;
    char name[24]{};
    int rssi = -1000;
};

struct Search {
    static constexpr unsigned LIMIT = 12;
    Candidate recent[LIMIT], best;
    unsigned count = 0, next = 0;
    char want[24]{};  // empty for manual pairing, otherwise require this name

    template <typename T, size_t N>
    static constexpr bool same(const T (&a)[N], const T* b) {
        for (size_t i = 0; i < N; ++i)
            if (a[i] != b[i]) return false;
        return true;
    }

    constexpr void observe(const uint8_t* addr, uint8_t type, int rssi, const uint8_t* p, size_t n) {
        bool hr = false;
        char name[24]{};
        for (size_t i = 0; i < n;) {
            size_t len = p[i++];
            if (!len || len > n - i) break;
            uint8_t field = p[i];
            const uint8_t* v = p + i + 1;
            size_t size = len - 1;
            if (field == 0x02 || field == 0x03) {
                for (size_t j = 0; j + 1 < size; j += 2)
                    if (v[j] == 0x0D && v[j + 1] == 0x18) hr = true;
            } else if (field == 0x19 && size >= 2) {
                if (((v[0] | (v[1] << 8)) >> 6) == 13) hr = true;
            } else if (field == 0x08 || field == 0x09) {
                size_t chars = size < sizeof(name) ? size : sizeof(name) - 1;
                for (size_t j = 0; j < sizeof(name); ++j) name[j] = j < chars ? (char)v[j] : 0;
            }
            i += len;
        }
        if (!hr && !name[0]) return;
        unsigned k = 0;
        while (k < count && (recent[k].type != type || !same(recent[k].addr, addr))) ++k;
        if (k == count) {
            k = next;
            next = (next + 1) % LIMIT;
            if (count < LIMIT) ++count;
            recent[k] = Candidate{};
            for (unsigned j = 0; j < 6; ++j) recent[k].addr[j] = addr[j];
            recent[k].type = type;
        }
        Candidate& c = recent[k];
        c.hr |= hr;
        if (name[0])
            for (size_t j = 0; j < sizeof(name); ++j) c.name[j] = name[j];
        if (rssi > c.rssi) c.rssi = rssi;
        if (c.hr && (!want[0] || same(c.name, want)) && c.rssi >= best.rssi) best = c;
    }
};

}  // namespace receiver
