/* esp_ota_* boundary: records Flash operations and injects failures. */
#pragma once
#include <cstddef>
#include <cstdint>
#include "esp_err.h"
#include "esp_partition.h"
using esp_ota_handle_t = uint32_t;
inline esp_partition_t test_running_partition = {0x10000U, 0x1F0000U, 0x10U};
inline esp_partition_t test_next_partition = {0x200000U, 0x1F0000U, 0x11U};
inline unsigned test_flash_begins = 0U, test_ota_flash_writes = 0U, test_flash_aborts = 0U, test_boot_switches = 0U;
inline bool test_flash_begin_ok = true, test_flash_write_ok = true, test_flash_end_ok = true, test_flash_switch_ok = true;
inline void (*test_ota_end_hook)() = nullptr;
inline const esp_partition_t *esp_ota_get_running_partition() { return &test_running_partition; }
inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) { return &test_next_partition; }
inline esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *out) {
    test_flash_begins++;
    test_flash_bytes.clear();
    *out = 1U;
    return test_flash_begin_ok ? ESP_OK : ESP_FAIL;
}
inline esp_err_t esp_ota_write(esp_ota_handle_t, const void *data, size_t size) {
    test_ota_flash_writes++;
    if (!test_flash_write_ok) { return ESP_FAIL; }
    const auto *bytes = static_cast<const uint8_t *>(data);
    test_flash_bytes.insert(test_flash_bytes.end(), bytes, bytes + size);
    return ESP_OK;
}
inline esp_err_t esp_ota_end(esp_ota_handle_t) {
    if (test_ota_end_hook != nullptr) {
        auto hook = test_ota_end_hook;
        test_ota_end_hook = nullptr;
        hook();
    }
    return test_flash_end_ok ? ESP_OK : ESP_FAIL;
}
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t *) {
    if (!test_flash_switch_ok) { return ESP_FAIL; }
    test_boot_switches++;
    return ESP_OK;
}
inline esp_err_t esp_ota_abort(esp_ota_handle_t) { test_flash_aborts++; return ESP_OK; }
