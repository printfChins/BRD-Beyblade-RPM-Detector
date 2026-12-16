/*
 * BPX 韌體入口：電池檢查及開機畫面後才初始化 BLE，再啟動量測。
 * READY / 採樣 / OTA 固定 80 MHz，其餘閒置降頻（見 brd_power.cpp）。
 * GPIO3 下降緣到下降緣為一圈，原始 RPM 即時計算並完整保存在 RAM。
 * LOAD 去抖預設 50 ms、2.5 秒 MAX 自鎖；LOAD / AUTO / TRIGGER 共用可設定的 MAX 百分比結束（預設 30%）。
 */
#include <esp_system.h>
#include <nvs_flash.h>
#include "brd_time.h"
#include "brd_battery.h"
#include "brd_bbp.h"
#include "brd_config.h"
#include "brd_io.h"
#include "brd_measurement.h"
#include "brd_oled.h"
#include "brd_power.h"
#include "brd_settings.h"
#include "brd_settings_ble.h"
#include "brd_settings_usb.h"
#include "brd_ota.h"
#include "brd_ble_identity.h"

static void storage_begin(void) {
    /* NVS 頁面已滿或格式版本不同時清除後重建。 */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        if (nvs_flash_erase() == ESP_OK) { err = nvs_flash_init(); }
    }
    (void)err;
}

/* READY / 採樣需要固定 80 MHz；OTA 期間也不降頻，避免拖慢 Flash 寫入與 BLE 傳輸。 */
static void update_cpu_speed(void) {
    brd_power_set_full_speed(brd_measurement_full_speed_required() || brd_ota_is_busy());
}

static void setup(void) {
    brd_power_begin();
    storage_begin();
    /* 所有硬體與量測啟動前，先載入 Flash 設定。 */
    brd_settings_begin();
    brd_ble_identity_begin(); /* 首次使用預設 BEYBLADE_TOOL01。 */
    /* USB 設定不受藍牙停用影響，開機就開始接收。 */
    brd_settings_usb_begin();
    brd_io_begin();
    brd_battery_begin();
    brd_oled_begin();
    brd_battery_update();
    if (brd_battery_measurement_allowed()) {
        brd_bbp_begin();
        brd_battery_update();
    }
    if (brd_battery_measurement_allowed()) {
        brd_measurement_begin();
    } else {
        brd_measurement_stop();
        brd_bbp_stop();
    }
    update_cpu_speed();
    /* 初始化都完成才確認韌體可用；初始化中當機時，舊 bootloader 仍會退回上一版。 */
    brd_ota_confirm_running_image();
}
static void loop(void) {
    brd_battery_update();
    if (!brd_battery_measurement_allowed()) {
        brd_measurement_stop();
        brd_bbp_stop();
        update_cpu_speed();
        /* SOC 恢復穩定後先保存 dirty 紀錄，成功才重啟，避免清除被撤回。 */
        if (brd_battery_restart_required() && brd_bbp_prepare_restart()) {
            esp_restart();
        }
        /* 低電時 USB 仍可識別與讀取設定，修改由設定模組回覆 BUSY。 */
        brd_settings_usb_update();
        brd_oled_update();
        brd_delay_ms(BATTERY_LOW_LOOP_DELAY_MS);
        return;
    }
    /* OTA 持有量測 pause，不重新處理 GPIO / RPM 事件。 */
    if (!brd_ota_is_busy()) {
        brd_measurement_begin();
        brd_measurement_update();
    }
    /* 進入 READY 的同一輪立即鎖定 80 MHz，早於第一個 RPM 下降緣。 */
    update_cpu_speed();
    /*
        RPM 量測為最高優先：進行中完全略過主 loop 的 OTA/BBP Notify/設定傳輸/NVS。
        不強制 BLE 斷線，僅延後應用層傳輸；電池保護與 OLED 仍維持運作。
    */
    if (!brd_measurement_capture_active()) {
        brd_ota_update();
        const bool ota_busy = brd_ota_is_busy();
        const bool storage_allowed = !ota_busy && brd_measurement_storage_allowed();
        if (!ota_busy && !brd_settings_bluetooth_allowed(brd_io_is_charging())) {
            brd_bbp_stop();
        } else if (storage_allowed) {
            brd_bbp_begin();
        }
        brd_bbp_update(storage_allowed);
        brd_settings_ble_update();
        brd_settings_usb_update();
        if (!ota_busy) {
            brd_settings_update();
            if (!brd_settings_model().pending()) { brd_ble_identity_update(); }
        }
    }
    brd_oled_update();
    brd_delay_ms(MAIN_LOOP_DELAY_MS);
}

extern "C" void app_main(void) {
    setup();
    for (;;) { loop(); }
}
