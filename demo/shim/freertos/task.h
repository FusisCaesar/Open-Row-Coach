#pragma once
#include "FreeRTOS.h"

typedef void (*TaskFunction_t)(void*);
typedef struct DemoTask* TaskHandle_t;

// A task body here is always `for (;;) { ulTaskNotifyTake(..., portMAX_DELAY); work; }`. With one
// thread, a notification runs the body from the top. When the body asks to wait with nothing pending,
// ulTaskNotifyTake unwinds it, which is the same as blocking until the next notification.
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack, void* arg, UBaseType_t prio,
                                   TaskHandle_t* out, BaseType_t core);
BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack, void* arg, UBaseType_t prio,
                       TaskHandle_t* out);
BaseType_t xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t wait);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t task);
inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 8192; }
