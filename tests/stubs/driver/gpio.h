/* GPIO driver boundary: interrupt handlers are captured in test_interrupts. */
#pragma once
#include <cstdint>
#include "esp_err.h"
#include "hal/gpio_types.h"

extern void (*test_interrupts[32])(void *);
typedef void (*gpio_isr_t)(void *);
struct gpio_config_t {
    uint64_t pin_bit_mask;
    gpio_mode_t mode;
    gpio_pullup_t pull_up_en;
    gpio_pulldown_t pull_down_en;
    gpio_int_type_t intr_type;
};
inline esp_err_t gpio_config(const gpio_config_t *) { return ESP_OK; }
inline esp_err_t gpio_install_isr_service(int) { return ESP_OK; }
inline esp_err_t gpio_set_intr_type(gpio_num_t, gpio_int_type_t) { return ESP_OK; }
inline esp_err_t gpio_isr_handler_add(gpio_num_t pin, gpio_isr_t handler, void *) {
    test_interrupts[pin] = handler;
    return ESP_OK;
}
inline esp_err_t gpio_isr_handler_remove(gpio_num_t pin) {
    test_interrupts[pin] = nullptr;
    return ESP_OK;
}
inline esp_err_t gpio_intr_enable(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_intr_disable(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_set_pull_mode(gpio_num_t, gpio_pull_mode_t) { return ESP_OK; }
inline esp_err_t gpio_set_level(gpio_num_t, uint32_t) { return ESP_OK; }
inline int gpio_get_level(gpio_num_t) { return 1; }
