#include <M5Unified.h>

#include "demo_clock.h"

#define M5UNIFIED_IMPLEMENTATION
#include <utility/Touch_Class.inl>

M5Object M5;
HardwareSerial Serial;
HardwareSerial Serial1;
EspClass ESP;

namespace {
uint64_t g_us = 100000ull * 1000;  // starts a little after "boot" so nothing sees time zero
}

namespace demo {
uint64_t nowUs() { return g_us; }
void advanceUs(uint64_t us) { g_us += us; }
}  // namespace demo

uint32_t millis() { return (uint32_t)(g_us / 1000); }
uint32_t micros() { return (uint32_t)g_us; }
void delay(uint32_t) {}

void DemoTouch::feed(uint32_t ms, bool down, int x, int y) {
    m5gfx::touch_point_t tp;
    tp.x = (int16_t)x;
    tp.y = (int16_t)y;
    tp.size = 1;
    tp.id = 0;
    _touch_raw[0] = tp;
    _last_msec = ms;
    if (down) {
        update_detail(&_touch_detail[0], ms, true, &tp);
        _detail_count = 1;
    } else {
        _detail_count = update_detail(&_touch_detail[0], ms, false, nullptr) ? 1 : 0;
    }
}

namespace {
struct DemoTaskImpl {
    TaskFunction_t fn;
    void* arg;
    bool pending = false;
    bool running = false;
    struct Blocked {};
};
DemoTaskImpl* g_current = nullptr;
}  // namespace
struct DemoTask : DemoTaskImpl {};

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char*, uint32_t, void* arg, UBaseType_t, TaskHandle_t* out,
                                   BaseType_t) {
    auto* t = new DemoTask;
    t->fn = fn;
    t->arg = arg;
    if (out) *out = t;
    return pdPASS;
}
BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack, void* arg, UBaseType_t prio,
                       TaskHandle_t* out) {
    return xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, 0);
}

BaseType_t xTaskNotifyGive(TaskHandle_t task) {
    task->pending = true;
    if (task->running) return pdPASS;
    task->running = true;
    DemoTaskImpl* outer = g_current;
    g_current = task;
    try {
        task->fn(task->arg);
    } catch (const DemoTaskImpl::Blocked&) {
    }
    g_current = outer;
    task->running = false;
    return pdPASS;
}

uint32_t ulTaskNotifyTake(BaseType_t, TickType_t) {
    if (g_current && g_current->pending) {
        g_current->pending = false;
        return 1;
    }
    throw DemoTaskImpl::Blocked{};
}

void vTaskDelay(TickType_t) {}
void vTaskDelete(TaskHandle_t) {}
