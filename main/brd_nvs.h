#pragma once

#include <cstddef>
#include "nvs.h"

// All persistent BRD records use the NVS blob type, including one-byte values.
class BrdNvs {
public:
    BrdNvs() = default;
    ~BrdNvs() { end(); }
    BrdNvs(const BrdNvs&) = delete;
    BrdNvs& operator=(const BrdNvs&) = delete;

    bool begin(const char* name, bool read_only) {
        if (handle_ != 0) { return false; }
        return nvs_open(name, read_only ? NVS_READONLY : NVS_READWRITE, &handle_) == ESP_OK;
    }

    void end() {
        if (handle_ != 0) {
            nvs_close(handle_);
            handle_ = 0;
        }
    }

    bool isKey(const char* key) const {
        return handle_ != 0 && nvs_find_key(handle_, key, nullptr) == ESP_OK;
    }

    size_t getBytesLength(const char* key) const {
        return getBytes(key, nullptr, 0);
    }

    size_t getBytes(const char* key, void* buffer, size_t capacity) const {
        return handle_ != 0 && nvs_get_blob(handle_, key, buffer, &capacity) == ESP_OK ? capacity : 0;
    }

    size_t putBytes(const char* key, const void* buffer, size_t size) const {
        if (handle_ == 0 || nvs_set_blob(handle_, key, buffer, size) != ESP_OK) { return 0; }
        return nvs_commit(handle_) == ESP_OK ? size : 0;
    }

private:
    nvs_handle_t handle_ = 0;
};
