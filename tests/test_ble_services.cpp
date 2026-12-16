/* 完整 GATT：BBP、設定與 OTA 三個服務、特徵屬性，以及網頁辨識用的型號與版本。 */
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include "test_host.h"
#include "brd_ble_fake.h"
#include "brd_bbp.h"
#include "brd_ble_identity.h"
#include "brd_config.h"
#include "brd_measurement.h"
#include "brd_ota.h"
#include "brd_settings.h"
#include "brd_settings_ble.h"

uint64_t test_clock_us = 100000U;
void (*test_interrupts[32])(void *) = {};
bool test_notify_ok = true;
std::map<std::string, std::vector<uint8_t>> test_nvs;
unsigned test_flash_writes = 0U;
bool test_flash_fail = false;

static brd_settings::Manager g_model({0U, 1U, 30U, 2000U, BATTERY_CAPACITY_200_MAH, OLED_MAX_HOLD_MS}, 60000U);
bool brd_battery_measurement_allowed() { return true; }
uint8_t brd_battery_get_percent() { return 80U; }
bool brd_io_is_charging() { return false; }
bool brd_measurement_capture_active() { return false; }
bool brd_measurement_modifications_allowed() { return true; }
bool brd_measurement_pause_for_settings() { return true; }
void brd_measurement_resume_after_settings(bool) {}
brd_display_t brd_measurement_get_display() { return {}; }
bool brd_settings_bluetooth_allowed(bool) { return true; }
bool brd_settings_save_pending() { return false; }
const brd_settings::Manager &brd_settings_model() { return g_model; }
void brd_settings_discard_draft() { (void)g_model.discard_staged(); }
brd_settings::Status brd_settings_process_request(const uint8_t *data, size_t size, uint8_t *out) {
    return brd_settings::handle_request(g_model, data, size, true, out);
}
bool brd_settings_take_completion(uint8_t *) { return false; }
bool brd_settings_usb_owns_draft() { return false; }
void brd_oled_update() {}

static std::string text(const brd_ble::Characteristic *characteristic) {
    const auto bytes = test_ble::value(characteristic);
    return std::string(bytes.begin(), bytes.end());
}

static void expect(const char *uuid, uint16_t properties) {
    const auto *characteristic = test_ble::characteristic(uuid);
    if (characteristic == nullptr || test_ble::properties(characteristic) != properties) {
        std::printf("FAIL: %s\n", uuid);
        assert(false);
    }
}

int main() {
    brd_ble_identity_begin();
    assert(brd_bbp_begin() && brd_bbp_is_started());
    assert(test_ble::advertising() && test_scan_name == BBP_DEVICE_NAME_DEFAULT);

    using namespace brd_ble;
    expect(BBP_CHARACTERISTIC_UUID, Notify | Write | WriteWithoutResponse);
    expect(SETTINGS_REQUEST_UUID, Write);
    expect(SETTINGS_RESPONSE_UUID, Read | Notify);
    expect(SETTINGS_DISPLAY_PAGE_UUID, Read | Write);
    expect(SETTINGS_FW_VERSION_UUID, Read);
    expect(SETTINGS_DEVICE_NAME_UUID, Read | Write);
    expect(SETTINGS_DEVICE_NAME_STATUS_UUID, Read);
    expect(SETTINGS_BATTERY_CAPACITY_UUID, Read);
    expect(SETTINGS_HOLD_DURATION_UUID, Read);
    expect(SETTINGS_CHARGE_CURRENT_UUID, Read);
    expect(SETTINGS_OLED_ROTATION_UUID, Read);
    expect(SETTINGS_BLUETOOTH_DISABLED_UUID, Read);
    expect(OTA_CONTROL_UUID, Write);
    expect(OTA_DATA_UUID, Write | WriteWithoutResponse);
    expect(OTA_STATUS_UUID, Read | Notify);
    expect(OTA_TARGET_UUID, Read);
    expect(OTA_VERSION_UUID, Read);

    /* 型號與版本不需要 callback，連線前即可讀取。 */
    assert(text(test_ble::characteristic(OTA_TARGET_UUID)) == "BRD_BPX_OTA_IMAGE_V1_C3");
    assert(text(test_ble::characteristic(OTA_TARGET_UUID)) == brd_ota::IMAGE_TAG);
    assert(text(test_ble::characteristic(OTA_VERSION_UUID)) == PROJECT_FIRMWARE_VERSION);
    const test_ble::Peer peer(1U);
    test_ble::read(test_ble::characteristic(SETTINGS_FW_VERSION_UUID), peer);
    assert(text(test_ble::characteristic(SETTINGS_FW_VERSION_UUID)) == PROJECT_FIRMWARE_VERSION);

    brd_bbp_stop();
    assert(!brd_bbp_is_started() && test_deinit_calls == 1U && test_ble::characteristic(OTA_TARGET_UUID) == nullptr);
    test_clock_us += BBP_RETRY_INTERVAL_MS * 1000U;
    assert(brd_bbp_begin() && test_ble::characteristic(OTA_VERSION_UUID) != nullptr);
    std::puts("PASS: BBP, settings and OTA services with model/version characteristics, stop and restart.");
}
