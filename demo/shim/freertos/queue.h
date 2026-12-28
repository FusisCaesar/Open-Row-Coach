#pragma once
#include <string.h>

#include <deque>
#include <vector>

#include "FreeRTOS.h"

struct DemoQueue {
    size_t item, cap;
    std::deque<std::vector<uint8_t>> items;
};
typedef DemoQueue* QueueHandle_t;

inline QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item) { return new DemoQueue{item, len, {}}; }
inline BaseType_t xQueueSend(QueueHandle_t q, const void* v, TickType_t) {
    if (q->items.size() >= q->cap) return pdFALSE;
    q->items.emplace_back((const uint8_t*)v, (const uint8_t*)v + q->item);
    return pdTRUE;
}
inline BaseType_t xQueueReceive(QueueHandle_t q, void* v, TickType_t) {
    if (q->items.empty()) return pdFALSE;
    memcpy(v, q->items.front().data(), q->item);
    q->items.pop_front();
    return pdTRUE;
}
inline UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return (UBaseType_t)q->items.size(); }
