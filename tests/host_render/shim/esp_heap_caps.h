#pragma once

// Host stand-in for the ESP-IDF heap and FreeRTOS calls that src/map_view.cpp makes. Single threaded,
// so the mutex is a no-op.
#include <stdint.h>
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM 0
inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void heap_caps_free(void* p) { free(p); }

typedef void* SemaphoreHandle_t;
#define portMAX_DELAY 0xFFFFFFFFu
inline SemaphoreHandle_t xSemaphoreCreateMutex() { return (SemaphoreHandle_t)1; }
inline int xSemaphoreTake(SemaphoreHandle_t, uint32_t) { return 1; }
inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }

#include <algorithm>
#include <stdio.h>
using std::max;
using std::min;

struct HostSerial {
    void println(const char* s) { fprintf(stderr, "%s\n", s); }
};
inline HostSerial Serial;
