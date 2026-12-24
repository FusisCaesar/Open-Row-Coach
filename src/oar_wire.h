#pragma once

#include <stddef.h>
#include <stdint.h>

// Control protocol v1. Both targets are little-endian. Changing the wire
// format requires a new service UUID, independent of telemetry revisions.
namespace oarwire {
constexpr const char* SERVICE = "462ffd99-87a0-43fc-bd00-6f9d30b10001";
constexpr const char* ENROLL  = "462ffd99-87a0-43fc-bd00-6f9d30b10002";
constexpr const char* RX      = "462ffd99-87a0-43fc-bd00-6f9d30b10003";
constexpr const char* TX      = "462ffd99-87a0-43fc-bd00-6f9d30b10004";
constexpr size_t CHUNK = 2048;
constexpr size_t KEY_SIZE = 32;

enum class Action : uint8_t { Link, Status, Rate, Start, Stop, Shutdown, Update, Unlink };

#pragma pack(push, 1)
struct Request {
    Action action;
    uint16_t id;
    uint8_t hz;
    uint32_t token;
};
struct Reply {
    uint32_t token;
    uint64_t hardware;
    uint16_t id;
    uint8_t hz, battery;
    uint8_t calibration, ota;
    char version[24], recorder[12], error[64];
};
struct Ack {
    uint32_t offset;
    char error[64];
};
#pragma pack(pop)
static_assert(sizeof(Request) == 8 && sizeof(Reply) == 118 && sizeof(Ack) == 68);

constexpr bool matches(const Request& q, const Reply& r, uint64_t expectedHardware) {
    return q.token == r.token && q.id != 0 && q.id == r.id && r.hardware != 0 &&
           r.calibration <= 1 && r.ota <= 1 && !(r.calibration && r.ota) &&
           (!expectedHardware || expectedHardware == r.hardware) &&
           !r.version[sizeof(r.version) - 1] && !r.recorder[sizeof(r.recorder) - 1] &&
           !r.error[sizeof(r.error) - 1];
}

constexpr bool canInstall(bool standard, bool hasSlot, int tabBattery, int stickBattery, bool recording) {
    return standard && hasSlot && !recording && (tabBattery == -2 || (tabBattery >= 25 && tabBattery <= 100)) &&
           stickBattery >= 25 && stickBattery <= 100;
}

constexpr bool accepted(const Ack& ack, uint32_t expected) {
    return !ack.error[0] && ack.offset == expected;
}
}  // namespace oarwire
