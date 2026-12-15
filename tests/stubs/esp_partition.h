/* App partition boundary; the OTA stub fills test_flash_bytes. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "esp_err.h"
constexpr uint8_t ESP_PARTITION_SUBTYPE_APP_OTA_0 = 0x10U;
constexpr uint8_t ESP_PARTITION_SUBTYPE_APP_OTA_15 = 0x1FU;
struct esp_partition_t { uint32_t address; uint32_t size; uint8_t subtype; };
inline std::vector<uint8_t> test_flash_bytes;
inline bool test_flash_read_ok = true, test_flash_corrupt_on_read = false;
inline esp_err_t esp_partition_read(const esp_partition_t *, size_t offset, void *out, size_t length) {
    if (!test_flash_read_ok || offset + length > test_flash_bytes.size()) { return ESP_FAIL; }
    auto *bytes = static_cast<uint8_t *>(out);
    for (size_t i = 0; i < length; i++) { bytes[i] = test_flash_bytes[offset + i]; }
    if (test_flash_corrupt_on_read && offset == 0U && length > 5U) { bytes[5] ^= 1U; }
    return ESP_OK;
}
