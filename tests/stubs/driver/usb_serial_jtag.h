/* USB Serial/JTAG 驅動替身：test_usb::rx 是主機送來的資料，test_usb::tx 收集裝置送出的資料。 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef struct {
    uint32_t tx_buffer_size;
    uint32_t rx_buffer_size;
} usb_serial_jtag_driver_config_t;
#define USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT() usb_serial_jtag_driver_config_t{256U, 256U}

namespace test_usb {
inline std::string rx;
inline std::string tx;
/* false 模擬主機沒有讀取、傳送緩衝已滿。 */
inline bool host_reading = true;
inline unsigned installs = 0U;
}

inline esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *) {
    test_usb::installs++;
    return ESP_OK;
}
inline int usb_serial_jtag_read_bytes(void *buffer, uint32_t length, TickType_t) {
    const size_t count = test_usb::rx.size() < length ? test_usb::rx.size() : length;
    std::memcpy(buffer, test_usb::rx.data(), count);
    test_usb::rx.erase(0U, count);
    return static_cast<int>(count);
}
inline int usb_serial_jtag_write_bytes(const void *source, size_t size, TickType_t) {
    if (!test_usb::host_reading) { return 0; }
    test_usb::tx.append(static_cast<const char *>(source), size);
    return static_cast<int>(size);
}
