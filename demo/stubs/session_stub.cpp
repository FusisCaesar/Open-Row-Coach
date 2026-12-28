// STUB. Marks the place of the recording input. The page hands the recording's card files to
// demo_load_session as text; the real one (stubs/replay.cpp of the replay branch, same names and
// arguments) takes over these symbols and this file is then deleted. Until then the tablet runs without
// sensor data and these only accept the call.
#include <emscripten.h>

extern "C" {

// The data format of the recording files this build reads.
__attribute__((weak)) EMSCRIPTEN_KEEPALIVE int demo_format() { return 1; }

// Replaces the recording with card files given as text. Returns 0, -1 for a format this build does not read,
// -2 for a file it cannot read.
__attribute__((weak)) EMSCRIPTEN_KEEPALIVE int demo_load_session(int format, const char* imu, const char* seconds,
                                                                 const char* oars, const char* oarlive,
                                                                 const char* info) {
    (void)imu, (void)seconds, (void)oars, (void)oarlive, (void)info;
    return format == 1 ? 0 : -1;
}

// What went wrong in the last demo_load_session.
__attribute__((weak)) EMSCRIPTEN_KEEPALIVE const char* demo_error() { return ""; }
}
