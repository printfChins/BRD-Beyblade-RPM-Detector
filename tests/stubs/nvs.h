/* NVS blob store backed by test_nvs; keys are "<namespace>/<key>". */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "esp_err.h"

typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY = 0, NVS_READWRITE = 1 } nvs_open_mode_t;

extern std::map<std::string, std::vector<uint8_t>> test_nvs;
extern unsigned test_flash_writes;
extern bool test_flash_fail;
inline bool test_nvs_open_ok = true, test_nvs_read_ok = true;

inline std::map<nvs_handle_t, std::string> &test_nvs_handles() {
    static std::map<nvs_handle_t, std::string> handles;
    return handles;
}
inline std::string test_nvs_key(nvs_handle_t handle, const char *key) {
    return test_nvs_handles().at(handle) + key;
}
inline esp_err_t nvs_open(const char *name, nvs_open_mode_t, nvs_handle_t *out) {
    static nvs_handle_t next = 1U;
    if (!test_nvs_open_ok) { return ESP_ERR_NVS_NOT_FOUND; }
    *out = next++;
    test_nvs_handles()[*out] = std::string(name) + "/";
    return ESP_OK;
}
inline void nvs_close(nvs_handle_t handle) { test_nvs_handles().erase(handle); }
inline esp_err_t nvs_find_key(nvs_handle_t handle, const char *key, void *) {
    return test_nvs.count(test_nvs_key(handle, key)) != 0U ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *length) {
    const auto entry = test_nvs.find(test_nvs_key(handle, key));
    if (entry == test_nvs.end()) { return ESP_ERR_NVS_NOT_FOUND; }
    if (out == nullptr) { *length = entry->second.size(); return ESP_OK; }
    if (!test_nvs_read_ok) { return ESP_FAIL; }
    if (*length < entry->second.size()) { return ESP_ERR_NVS_INVALID_LENGTH; }
    if (!entry->second.empty()) { std::memcpy(out, entry->second.data(), entry->second.size()); }
    *length = entry->second.size();
    return ESP_OK;
}
inline esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t length) {
    test_flash_writes++;
    if (test_flash_fail) { return ESP_FAIL; }
    const auto *bytes = static_cast<const uint8_t *>(data);
    test_nvs[test_nvs_key(handle, key)] = std::vector<uint8_t>(bytes, bytes + length);
    return ESP_OK;
}
inline esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
