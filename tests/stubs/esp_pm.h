#pragma once
#include "esp_err.h"
enum esp_pm_lock_type_t { ESP_PM_CPU_FREQ_MAX, ESP_PM_APB_FREQ_MAX, ESP_PM_NO_LIGHT_SLEEP };
typedef struct esp_pm_lock *esp_pm_lock_handle_t;
struct esp_pm_config_t { int max_freq_mhz; int min_freq_mhz; bool light_sleep_enable; };
inline esp_err_t esp_pm_lock_create(esp_pm_lock_type_t, int, const char *, esp_pm_lock_handle_t *handle) {
    *handle = reinterpret_cast<esp_pm_lock_handle_t>(1);
    return ESP_OK;
}
inline esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t) { return ESP_OK; }
inline esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t) { return ESP_OK; }
inline esp_err_t esp_pm_configure(const void *) { return ESP_OK; }
