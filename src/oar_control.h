#pragma once

#include "oar_wire.h"

namespace oarctl {
using oarwire::Action;
struct View {
    bool capable = false, linked = false, known = false, calibration = false, ota = false;
    bool busy = false, failed = false;
    uint8_t hz = 0;
    int battery = -1, percent = 0;
    char version[24]{}, recorder[12]{}, message[80]{};
};

View view(uint16_t id);
bool busy();
bool installing();
bool blocksRecording();
bool request(uint16_t id, Action action, uint8_t hz = 0);
bool refresh(const uint16_t* ids, int count);
bool update(const uint16_t* ids, int count);
void cancel();
int code(uint16_t id);
void confirm(uint16_t id);

// Scanner callback and radio owner, respectively.
void assign(int slot, uint16_t id);
void observe(int slot, const uint8_t* addr, uint8_t type, bool capable);
bool pending();
void service(bool radioReady, bool (*scanStart)(), bool (*scanStop)());
}  // namespace oarctl
