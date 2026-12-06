#pragma once

#include <stdint.h>

// CPU load and memory, for the Settings -> SYSTEM tab. Call update() from the main loop; it measures once
// a second, so get() always shows the last full second. Both are meant for the main loop task.
namespace sysinfo {

constexpr int CORES = 2;

struct Info {
    float cpuPct[CORES] = {-1, -1};  // share of the last second each core was busy, -1 until measured
    int cpuMhz = 0;

    // Internal RAM, bytes. The BLE stack and the tasks live here.
    uint32_t heapFree = 0, heapTotal = 0;
    uint32_t heapLargest = 0;  // biggest block that could still be allocated (fragmentation)
    uint32_t heapLowest = 0;   // least that was free at any time since boot
    // External RAM (PSRAM): sprites, maps, tracks.
    uint32_t psramFree = 0, psramTotal = 0;

    uint32_t uptimeS = 0;
};

void update();
Info get();

// Why the chip last started, by name: POWERON (power was cut and came back), EXT (the reset line, the Reset
// button), SW (ESP.restart), PANIC, WDT, BROWNOUT, USB (the host reset it over the cable), and so on. After a
// press on the Power button this tells a reset from a power cycle.
const char* resetReason();

}  // namespace sysinfo
