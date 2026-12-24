#pragma once

// What an oar sensor (M5Stack StickS3, see stick/) broadcasts, and what OpenRowCoach listens for.
// Shared by both firmwares: the stick build adds ../src to its include path.
//
// Telemetry uses manufacturer data in advertisements, independent of optional
// control connections. Everything about the last stroke is repeated until the
// next stroke, so a lost packet costs nothing. All fields are little endian.
//
// The stick keeps its own clock (`ms`, milliseconds since it started). Stroke times are sent as
// "this many ms before `ms`", so OpenRowCoach can place them on its own clock once it knows the offset
// between the two (see oars.cpp). OpenRowCoach never has to trust how quickly a packet got through.

#include <stddef.h>
#include <stdint.h>

namespace oarproto {

// Company id 0xFFFF is the one the Bluetooth SIG reserves for testing and internal use.
constexpr uint16_t COMPANY_ID = 0xFFFF;
constexpr uint8_t MAGIC = 0x4F;  // 'O'
constexpr uint8_t VERSION = 1;

// Bits of Packet::flags.
constexpr uint8_t FLAG_BUTTON = 0x01;   // button A is down right now: used to pair the stick
constexpr uint8_t FLAG_ZEROED = 0x02;   // the oar angle has been zeroed square to the boat
constexpr uint8_t FLAG_STROKE = 0x04;   // the stroke fields below hold a real stroke
constexpr uint8_t FLAG_AUTO_ZERO = 0x10;  // with FLAG_ZEROED: the stick found square itself, from the boat's surge
constexpr uint8_t FLAG_CONTROL = 0x20;  // supports the separate authenticated control service

constexpr uint16_t AGO_NONE = 0xFFFF;   // time too long ago to send

#pragma pack(push, 1)
struct Packet {
    uint8_t magic;         // MAGIC
    uint8_t version;       // VERSION
    uint16_t id;           // identifies the stick, from its MAC; shown on its screen
    uint8_t seq;           // counts packets, wraps
    uint8_t flags;         // FLAG_*
    uint32_t ms;           // stick clock when the packet was built
    int16_t angleDeci;     // oar angle now, 0.1 degree, 0 = square to the boat
    uint8_t battery;       // percent, 255 = unknown
    uint8_t strokeNo;      // counts strokes, wraps; a new value means a new stroke
    uint16_t catchAgoMs;   // catch of the last stroke, this long before `ms`
    uint16_t finishAgoMs;  // finish of the last stroke, this long before `ms`
    uint16_t recoveryMs;   // from the finish before it to this catch, 0 = unknown
    int16_t catchDeci;     // oar angle at the catch, 0.1 degree
    int16_t finishDeci;    // oar angle at the finish, 0.1 degree
};
#pragma pack(pop)

// Version 2 adds the blade: its turn about the shaft (feathering) and the tilt of the shaft, both now
// and per stroke. Every packet has the angles now; the stroke is spread over three pages, chosen by
// seq % 3, so each page still comes several times per stroke. OpenRowCoach takes both versions.
constexpr uint8_t VERSION_2 = 2;
constexpr uint8_t FLAG_BLADE = 0x08;  // featherDeci and tiltDeci hold a value
constexpr int16_t NONE16 = INT16_MIN;  // unknown, for the signed fields of version 2
constexpr int8_t NONE8 = INT8_MIN;
constexpr int PAGES = 3;
enum Page : uint8_t { PAGE_TIMES = 0, PAGE_ANGLES = 1, PAGE_BLADE = 2 };

#pragma pack(push, 1)
struct Packet2 {
    uint8_t magic;         // MAGIC
    uint8_t version;       // VERSION_2
    uint16_t id;
    uint8_t seq;           // counts packets, wraps; seq % 3 is the page
    uint8_t flags;         // FLAG_*
    uint32_t ms;           // stick clock when the packet was built
    uint8_t battery;       // percent, 255 = unknown
    int16_t angleDeci;     // oar angle now, 0.1 degree, 0 = square to the boat
    int16_t featherDeci;   // blade's turn now, 0.1 degree, 0 = square, about 900 feathered
    int16_t tiltDeci;      // shaft's tilt now, 0.1 degree, positive with the blade end up
    uint8_t strokeNo;      // the stroke the page belongs to
    union {
        struct {
            uint16_t catchAgoMs;   // as in Packet
            uint16_t finishAgoMs;
            uint16_t recoveryMs;
        } times;
        struct {
            int16_t catchDeci;
            int16_t finishDeci;
            int16_t featherDeci;   // how far the blade turned from square in the recovery before this catch
        } angles;
        struct {
            int16_t squareMs;      // blade half way square again this long before the catch (negative: after)
            int16_t featherMs;     // blade half way flat this long after the previous finish
            int8_t driveTiltHalf;  // shaft's tilt in the middle of the drive, 0.5 degree
            int8_t recoveryTiltHalf;  // and in the middle of the recovery before it
        } blade;
    };
};
#pragma pack(pop)

// Calibration sticks interleave one diagnostic after three ordinary v2 pages.
// This is a separate packet, never a stroke page or a pairing request. Its
// timestamp is the IMU sample time; accel and gyro alternate, not simultaneous.
constexpr uint8_t DIAGNOSTIC = 3;
constexpr uint8_t DIAG_GYRO = 1, DIAG_STILL = 2, DIAG_REC = 4, DIAG_AXIS = 8;
constexpr uint8_t DIAG_DRIVE = 16, DIAG_RECOVERY = 32;
#pragma pack(push, 1)
struct Diagnostic {
    uint8_t magic, version;
    uint16_t id;
    uint32_t ms;
    uint8_t flags;
    int8_t shaft[3];  // learned axis, 127 counts/unit; absent until DIAG_AXIS
    int16_t up[3];    // gyro-propagated gravity reference, 16384 counts/unit
    int16_t raw[3];   // accel at 2048/g or gyro at 16/(deg/s)
};
#pragma pack(pop)

// Manufacturer data is a 2 byte company id and then the packet. With the 3 byte flags field a legacy
// advertisement has 31 - 3 - 4 = 24 bytes left for the packet.
static_assert(sizeof(Packet) == 24, "the packet must fit a legacy advertisement");
static_assert(sizeof(Packet2) == 24, "the packet must fit a legacy advertisement");
static_assert(sizeof(Diagnostic) == 24, "the packet must fit a legacy advertisement");

// Finds a packet of the given version in a raw advertisement payload (a list of length, type, data
// fields). Returns false when it is not one of ours. `out` is only written on success.
template <typename P>
inline bool parseAs(const uint8_t* p, size_t len, uint8_t version, P& out) {
    for (size_t i = 0; i + 1 < len;) {
        size_t l = p[i];
        if (l == 0 || i + 1 + l > len) break;
        uint8_t type = p[i + 1];
        const uint8_t* d = p + i + 2;
        size_t n = l - 1;
        if (type == 0xFF && n == 2 + sizeof(P) && (d[0] | (d[1] << 8)) == COMPANY_ID && d[2] == MAGIC &&
            d[3] == version) {
            // memcpy, because the payload is not aligned.
            uint8_t* o = reinterpret_cast<uint8_t*>(&out);
            for (size_t k = 0; k < sizeof(P); k++) o[k] = d[2 + k];
            return true;
        }
        i += 1 + l;
    }
    return false;
}

inline bool parse(const uint8_t* p, size_t len, Packet& out) { return parseAs(p, len, VERSION, out); }
inline bool parse(const uint8_t* p, size_t len, Packet2& out) { return parseAs(p, len, VERSION_2, out); }
inline bool parse(const uint8_t* p, size_t len, Diagnostic& out) { return parseAs(p, len, DIAGNOSTIC, out); }

// Four hex digits, the way the stick shows its id and OpenRowCoach lists it. `out` needs 5 bytes.
inline void idText(uint16_t id, char* out) {
    static const char hex[] = "0123456789ABCDEF";
    out[0] = hex[(id >> 12) & 15];
    out[1] = hex[(id >> 8) & 15];
    out[2] = hex[(id >> 4) & 15];
    out[3] = hex[id & 15];
    out[4] = 0;
}

}  // namespace oarproto
