#pragma once
#include "esp_adc/adc_cali.h"
inline esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t *, adc_cali_handle_t *h) {
    *h = reinterpret_cast<void *>(1); return ESP_OK;
}
