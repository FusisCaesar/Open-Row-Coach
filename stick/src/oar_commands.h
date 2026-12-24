#pragma once

#include "oar_menu.h"
#include "oar_wire.h"

namespace oarcmd {
using oarwire::Action;

constexpr bool canEnroll(bool linked, bool compared, bool encrypted, bool authenticated, bool bonded,
                         uint8_t securityBytes, uint16_t mtu, size_t length) {
    return !linked && compared && encrypted && authenticated && !bonded && securityBytes == 16 &&
           mtu >= oarwire::KEY_SIZE + 3 && length == oarwire::KEY_SIZE;
}

constexpr bool enoughBattery(uint8_t percent) { return percent >= 25 && percent <= 100; }

constexpr size_t chunkLength(uint32_t received, uint32_t expected, uint32_t total) {
    if (received != expected || expected >= total) return 0;
    return total - expected < oarwire::CHUNK ? total - expected : oarwire::CHUNK;
}

// Only called after the PSK handshake. Link here is a status query proving
// possession of the newly provisioned key; it never changes authorization.
constexpr const char* check(const oarwire::Request& q, uint16_t id, bool calibration, bool recording,
                            bool ota, uint8_t battery) {
    if (!id || q.id != id) return "Wrong stick ID";
    switch (q.action) {
        case Action::Link:
        case Action::Status: return nullptr;
        case Action::Rate:
            return oarmenu::rates[oarmenu::rateIndex(q.hz)] == q.hz ? nullptr : "Invalid rate";
        case Action::Start:
        case Action::Stop: return calibration ? nullptr : "Not a calibration stick";
        case Action::Shutdown: return recording ? "Stop recording first" : nullptr;
        case Action::Update:
            if (calibration || !ota) return "Wireless update unavailable";
            if (recording) return "Stop recording first";
            return enoughBattery(battery) ? nullptr : "Stick needs 25% battery";
        default: return "Unsupported command";
    }
}

// Keep completed transitions across connections, including intervening status
// requests and local actions. A retry reports current state without toggling it.
struct RecorderHistory {
    oarwire::Request recent[8]{};
    unsigned next = 0;

    constexpr bool seen(const oarwire::Request& q) const {
        for (const auto& prev : recent)
            if (prev.id && prev.id == q.id && prev.action == q.action && prev.token == q.token) return true;
        return false;
    }
    constexpr void remember(const oarwire::Request& q) {
        recent[next] = q;
        next = (next + 1) % (sizeof(recent) / sizeof(recent[0]));
    }
};
}  // namespace oarcmd
