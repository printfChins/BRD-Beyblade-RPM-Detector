#pragma once
#include <cstring>
#include <deque>
#include <vector>
#include "FreeRTOS.h"
struct TestQueue { size_t capacity = 0, item_size = 0; std::deque<std::vector<uint8_t>> items; };
struct StaticQueue_t { TestQueue queue; };
using QueueHandle_t = TestQueue *;
/* Runs once before the next dequeue to interleave a BLE callback with the main loop. */
inline void (*test_queue_receive_hook)() = nullptr;
inline QueueHandle_t xQueueCreateStatic(size_t capacity, size_t size, uint8_t *, StaticQueue_t *control) {
    control->queue.capacity = capacity;
    control->queue.item_size = size;
    control->queue.items.clear();
    return &control->queue;
}
inline void xQueueReset(QueueHandle_t q) { q->items.clear(); }
inline int xQueueSend(QueueHandle_t q, const void *data, TickType_t) {
    if (q->items.size() >= q->capacity) { return pdFALSE; }
    const auto *bytes = static_cast<const uint8_t *>(data);
    q->items.emplace_back(bytes, bytes + q->item_size);
    return pdTRUE;
}
inline int xQueueReceive(QueueHandle_t q, void *data, TickType_t) {
    if (test_queue_receive_hook != nullptr) {
        auto hook = test_queue_receive_hook;
        test_queue_receive_hook = nullptr;
        hook();
    }
    if (q->items.empty()) { return pdFALSE; }
    std::memcpy(data, q->items.front().data(), q->item_size);
    q->items.pop_front();
    return pdTRUE;
}
