/* Host test clock and GPIO interrupt table shared by the stubs. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern uint64_t test_clock_us;
extern void (*test_interrupts[32])(void *);

inline uint32_t test_micros() { return static_cast<uint32_t>(test_clock_us); }
inline uint32_t test_millis() { return static_cast<uint32_t>(test_clock_us / 1000U); }
inline void test_delay_ms(uint32_t ms) { test_clock_us += static_cast<uint64_t>(ms) * 1000U; }
