#pragma once
#include "FreeRTOS.h"
extern uint64_t test_clock_us;
/* FreeRTOS 1 kHz tick: one tick is one millisecond of test time. */
inline void vTaskDelay(TickType_t ticks) { test_clock_us += static_cast<uint64_t>(ticks) * 1000U; }
#define taskYIELD() ((void)0)
