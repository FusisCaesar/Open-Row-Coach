#pragma once
#include "FreeRTOS.h"

struct DemoSemaphore {
    int count = 1;
};
typedef DemoSemaphore* SemaphoreHandle_t;

inline SemaphoreHandle_t xSemaphoreCreateMutex() { return new DemoSemaphore; }
inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() { return new DemoSemaphore; }
inline SemaphoreHandle_t xSemaphoreCreateBinary() {
    auto* s = new DemoSemaphore;
    s->count = 0;
    return s;
}
inline void vSemaphoreDelete(SemaphoreHandle_t s) { delete s; }
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
inline BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t) { return pdTRUE; }
