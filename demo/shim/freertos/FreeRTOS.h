#pragma once
// Single-threaded stand-ins for the few FreeRTOS calls the screens use. There is one thread, so
// a mutex is a counter, and a task only runs when something notifies it (see task.h).
#include <stdint.h>

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;

#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xFFFFFFFFu
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define tskNO_AFFINITY 0x7FFFFFFF
#define IRAM_ATTR
#define DRAM_ATTR
#define EXT_RAM_BSS_ATTR
#define EXT_RAM_ATTR

// Critical sections guard against another core or an interrupt; with one thread they have nothing to do.
struct portMUX_TYPE {
    int unused = 0;
};
#define portMUX_INITIALIZER_UNLOCKED {}
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define portENTER_CRITICAL_ISR(m) ((void)(m))
#define portEXIT_CRITICAL_ISR(m) ((void)(m))
