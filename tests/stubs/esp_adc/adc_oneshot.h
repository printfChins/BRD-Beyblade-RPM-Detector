/* ADC oneshot boundary: the reading is test_battery_mv / 2 (470k / 470k divider). */
#pragma once
#include <cstdint>
#include "esp_err.h"
using adc_unit_t = int;
using adc_channel_t = int;
using adc_bitwidth_t = int;
#define ADC_UNIT_1 1
#define ADC_CHANNEL_0 0
#define ADC_ULP_MODE_DISABLE 0
using adc_oneshot_unit_handle_t = void *;
struct adc_oneshot_unit_init_cfg_t { adc_unit_t unit_id; int ulp_mode; };
struct adc_oneshot_chan_cfg_t { int atten; adc_bitwidth_t bitwidth; };
extern int test_battery_mv;
extern bool test_adc_fail;
inline esp_err_t adc_oneshot_io_to_channel(int, adc_unit_t *unit, adc_channel_t *channel) {
    *unit = ADC_UNIT_1; *channel = ADC_CHANNEL_0; return ESP_OK;
}
inline esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *, adc_oneshot_unit_handle_t *h) {
    *h = reinterpret_cast<void *>(1); return ESP_OK;
}
inline esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t, adc_channel_t, const adc_oneshot_chan_cfg_t *) {
    return ESP_OK;
}
inline esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t, adc_channel_t, int *raw) {
    if (test_adc_fail) { return ESP_FAIL; }
    *raw = test_battery_mv / 2;
    return ESP_OK;
}
