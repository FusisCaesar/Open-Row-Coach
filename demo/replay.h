#pragma once
// The demo's stand-in for the sensors: a recording (the files the tablet writes to its card) played
// through the firmware's own IMU, GPS, heart rate and oar code. See README.md.

namespace demo {

// Starts the firmware modules the sensors feed, loads the bundled recording and plays it once with no
// screen, so the stroke detector has settled and the tiles have values when the first frame is drawn.
void replayBegin();

// One pass of the tablet's 10 ms loop: the next IMU sample, the GPS fixes, heart rate and oar packets
// that are due. Called before the firmware modules that read them.
void replayTick();

// The heart rate of the recording now, in beats per minute.
int replayHr();

}  // namespace demo
