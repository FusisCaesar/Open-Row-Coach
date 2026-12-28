#pragma once
#include <stdint.h>

// The demo has no real time. Everything that asks for the time reads this clock, and the page moves it
// forward, so pausing and 2x/4x speed are just a different step size.
namespace demo {
uint64_t nowUs();
void advanceUs(uint64_t us);
}  // namespace demo

namespace demo {
// "Restart" and "Power off" in the tablet's menu: the page starts a fresh tablet instead.
inline bool restartFlag = false;
inline void requestRestart() { restartFlag = true; }
}  // namespace demo
