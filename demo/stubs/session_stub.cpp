// STUB. Marks the place of the recording input: the page unpacks the recording's CSV files into a folder of
// the WebAssembly file system and calls demo_load_session(dir) with that folder's path. The real
// demo_load_session (the S0047 replay in stubs/device.cpp) takes over this symbol; delete this file when it
// lands. Until then the tablet runs without sensor data and this only accepts the call.
#include <emscripten.h>

extern "C" {

// Returns 1 when the recording was accepted, 0 when it could not be read.
__attribute__((weak)) EMSCRIPTEN_KEEPALIVE int demo_load_session(const char* dir) {
    (void)dir;
    return 1;
}
}
