#pragma once
#include <stdint.h>

// The demo has no real time. Everything that asks for the time reads this clock, and the page moves it
// forward, so pausing and 2x/4x speed are just a different step size.
namespace demo {
uint64_t nowUs();
void advanceUs(uint64_t us);

// The page asks for a picture after a few passes of the firmware loop. Only the last pass is seen, and the
// page's own time is up to one pass further: the oars are drawn there, so they move evenly.
inline bool lastPass = true;
inline int leadMs = 0;
}  // namespace demo

namespace demo {
// "Restart" and "Power off" in the tablet's menu: the page starts a fresh tablet instead.
inline bool restartFlag = false;
inline void requestRestart() { restartFlag = true; }
}  // namespace demo
