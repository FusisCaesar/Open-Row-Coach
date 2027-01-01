#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "oar_protocol.h"

// Oar sensors: one M5Stack StickS3 per measured oar, firmware in stick/.
//
// No connection is needed for rowing. Each broadcasts its oar angle and, for every stroke, when its catch and
// finish were (oar_protocol.h). OpenRowCoach listens with the scan that already runs in the hr task, which
// owns the Bluetooth stack; this module parses the packets, keeps the clocks of the sticks and the
// OpenRowCoach together, and compares every seat with the reference seat: the highest numbered seat that is
// online, the stroke seat in a crew boat (seat 1 is the bow).
//
// "Catch" and "finish" here are the turning points of the oar at the two ends of its arc, not the blade
// entering and leaving the water. Every stick measures them the same way, so seats can be compared.

namespace oars {

constexpr int MAX_SEATS = 8;
constexpr int MAX_SENSORS = 8;
enum class Side { Single, Port, Starboard };
enum class Distribution { SeatOrder, ActiveFirst };
struct BoatPlan;
inline constexpr uint16_t SEAT_COLOR[MAX_SEATS] = {0xF9A6, 0xFD20, 0xCE60, 0x2E66, 0x0555, 0x3B7F, 0x9B1F, 0xE81C};
constexpr uint32_t ONLINE_MS = 1500;  // a stick not heard for this long is offline

struct SensorView {
    bool paired = false;
    bool online = false;
    uint16_t id = 0;
    char idText[5] = "";
    char lid[3] = "";  // original seat and side, independent of the current boat
    uint32_t ageMs = 0;  // since the last packet
    int rssi = 0;
    int battery = -1;  // percent, -1 unknown
    bool zeroed = false;
    bool autoZero = false;  // zeroed by the stick itself rather than by hand
    float angleDeg = 0;  // oar angle now, positive with the handle towards the stern (the catch)
    float fanDeg = 0;    // OpenRowCoach display only; raw when line-up is off
    float featherDeg = NAN;  // live roll of this blade: square 0, feathered 90
    bool aligned = false, localZero = false;
    float packetsPerS = 0;
    int strokes = 0;  // strokes received since the app started
};

struct SeatView : SensorView {
    bool sculling = false, fallback = false;
    SensorView port, starboard;
    // The last stroke that was compared with the reference seat.
    bool hasStroke = false;
    float catchDeg = 0, finishDeg = 0, arcDeg = 0;
    float driveS = 0, recoveryS = 0;  // recovery 0 = unknown
    bool hasOffset = false;
    float catchOffsetMs = 0, finishOffsetMs = 0;  // positive = later than the reference seat

    // Over the last five strokes.
    int avgN = 0;
    bool avgHasOffset = false;
    float avgCatchOffsetMs = 0, avgFinishOffsetMs = 0;
    float avgArcDeg = 0, avgDriveS = 0, avgRecoveryS = 0;
};

// Match physical sticks once each, before the two sides of a seat are averaged.
struct CatchTiming {
    uint32_t roster = 0;
    int64_t reversalUs = 0;
    float squareMs = NAN;
};
CatchTiming catchTiming(int64_t hullUs);

struct View {
    bool lineUp = true;
    uint8_t boat = 0;
    bool mirrored = false, custom = false, hasCustom = false, hasKnownSensors = false;
    int paired = 0;  // seats with a stick
    int online = 0;
    int sensors = 0, sensorsOnline = 0;
    Side pairingSide = Side::Single;
    int ref = -1;  // reference seat index, -1 while no stick is online
    SeatView seat[MAX_SEATS];
    // How far apart the seats are: latest minus earliest, averaged over the last five strokes.
    bool hasSpread = false;
    float catchSpreadMs = 0, finishSpreadMs = 0;
    int pairingSeat = -1;  // seat waiting for a stick to be pressed, -1 when not pairing
};

void begin();
// Call often (main loop): compares new strokes with the reference seat, writes the log, runs the simulator.
void update();

View view(const BoatPlan* preview = nullptr);

// Read one physical sensor, never the combined seat. Keep this out of
// View: most screens don't need IMU packets for all eight seats.
struct Probe {
    uint16_t id = 0;
    uint32_t ageMs = UINT32_MAX, diagnosticAgeMs = UINT32_MAX;
    uint32_t stickMs = 0, generation = 0;
    int battery = -1, rssi = 0;
    bool zeroed = false;
    float sweep = 0, feather = 0, tilt = 0;
    int64_t catchUs = 0, finishUs = 0;
    oarproto::Diagnostic packet{};
};
Probe probe(int seat, Side side);

// Local display only. Sticks broadcast; these do not send a command or change recordings.
void toggleLineUp();
bool calibrateFan(int seat, bool manual, Side side);

// Settings side. Safe from any task.
// Returns the number of reused sensors, or -1 if the change was not saved.
bool planBoat(int index, Distribution mode, BoatPlan& plan);
int selectBoat(int index, bool flip = false, const BoatPlan* plan = nullptr);
void watchSavedSensors(bool enabled);
// Single returns to sweep. Port/Starboard places an existing single on that side.
bool setMode(int seat, Side existingSide);
bool startPairing(int seat, Side side);
void cancelPairing();
// Startup: identify the first nearby stick whose A button is pressed.
// No seat or control link changes until the user explicitly saves.
void identify();
uint16_t identified();
void cancelIdentify();
bool saveIdentified(int seat, Side side, uint16_t id);
bool forget(int seat, Side side);
bool hasSaved();          // at least one seat has a stick
uint32_t lastPacketMs();  // latest distinct packet from any paired seat; zero until heard
bool wantsScan();         // the Bluetooth task should listen: a stick is paired or one is being paired
int pairingSeat();

// One line for the serial status: per seat id, rssi and packets per second. Returns n.
size_t describe(char* out, size_t n);

// Bluetooth task side.
void onAdvert(const uint8_t* addr, uint8_t addrType, int rssi, const uint8_t* payload, size_t len);

#ifdef OPENROWCOACH_DEMO
// The browser demo has no Bluetooth. It sets the sticks of its recording on their seats and sides, then hands
// their packets to the code that handles a received version 2 packet. demoShow moves the drawn oar in between.
struct Assignments;
void demoCrew(const Assignments& crew);
void demoShow(uint16_t id, float angleDeg, float featherDeg);
void demoIngest2(uint16_t id, const oarproto::Packet2& p, int rssi, int64_t recvUs);
#endif

}  // namespace oars
