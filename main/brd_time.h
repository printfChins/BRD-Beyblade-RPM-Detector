#pragma once

#include <cstdint>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

inline uint32_t brd_micros() {
    return static_cast<uint32_t>(esp_timer_get_time());
}

inline uint32_t brd_millis() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

inline void brd_delay_ms(uint32_t milliseconds) {
    if (milliseconds == 0) {
        taskYIELD();
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(milliseconds));
}
