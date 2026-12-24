#pragma once

#include <stdint.h>

#if !SIM_MODE
#include "oar_tls.h"

namespace oarclient {
// One radio-owner worker, using the native address bytes from GAP discovery.
// Choose exactly one of enroll / secure per link. Always finish with disconnect,
// including after failure, before releasing the radio or starting a new link.
bool connect(const uint8_t* addr, uint8_t type);
bool enroll(const uint8_t* key);
bool secure(const uint8_t* key);
oarwire::Channel& channel();
void disconnect();

// Nonblocking UI operations. Display the comparison number with leading zeros.
int code();  // -1 unless awaiting confirmation
void confirm();
void cancel();
const char* error();
}  // namespace oarclient
#endif
