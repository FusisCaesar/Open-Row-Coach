#pragma once

#include "oar_package.h"

namespace oarcache {
struct View {
    bool busy, available, ready;
    int percent;
    char version[24], cached[24], message[96];
};

// available = signed remote version newer than the cache (or no cache).
// ready = verified cached package. Compare cached to each stick separately.
View view();
void download();  // async; always checks the sensor release first

// Single consumer. On success, read exactly header.size app bytes and close
// even on cancellation. open() rechecks the signature and digest offline.
bool open(oarpkg::Header& header);
bool read(uint8_t* data, size_t len);
void close();

// OTA integration: asynchronous SD scan and optional check under net::Transfer.
void begin();
void checkWhileConnected();
}  // namespace oarcache
