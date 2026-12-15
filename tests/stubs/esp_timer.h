#pragma once
#include <cstdint>
extern uint64_t test_clock_us;
inline int64_t esp_timer_get_time() { return static_cast<int64_t>(test_clock_us); }
