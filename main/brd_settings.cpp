/*
    開機載入 NVS；設定先暫存，量測結束或閒置才寫入 Flash。
    成功寫入並讀回一致後才套用，不在 ISR 或 BLE callback 寫入。
    模式切換保留最終 MAX、HOLD 與既有歷史。
*/
#include <cstring>

#include "brd_battery.h"
#include "brd_config.h"
#include "brd_io.h"
#include "brd_measurement.h"
#include "brd_nvs.h"
#include "brd_settings.h"
#include "brd_time.h"

static const brd_settings::Values g_defaults = {
    BRD_MEASUREMENT_MODE, BLE_OFF_WHILE_CHARGING,
    POST_LAUNCH_FINISH_PERCENT, AUTO_RPM_THRESHOLD,
    /* 出廠電池容量及 HOLD 由 brd_config.h 定義。 */
    BATTERY_NOMINAL_CAPACITY_MAH, OLED_MAX_HOLD_MS,
    /* 出廠電流 100 mA、正常顯示方向。 */
    BATTERY_CHARGE_CURRENT_MA, 0U,
    /* 出廠啟用藍牙。 */
    0U
};
static brd_settings::Manager g_model(g_defaults, RPM_VALID_MAX);
static bool g_write_attempted = false;
static uint32_t g_last_write_attempt_ms = 0U;
static bool g_completion_pending = false;
/* 斷線時 pending snapshot 保留，完成後再丟棄舊連線草稿。 */
static bool g_discard_after_save = false;
static uint8_t g_completion[brd_settings::RESPONSE_SIZE] = {};
static bool g_close_grace_active = false;
static uint32_t g_close_grace_start_ms = 0U;

void brd_settings_begin(void) {
    g_model.restore(g_defaults, false);
    g_write_attempted = g_completion_pending = g_close_grace_active = false;
    g_discard_after_save = false;
    BrdNvs nvs;
    if (!nvs.begin(SETTINGS_NVS_NAMESPACE, false)) { return; }
    uint8_t blob[brd_settings::STORAGE_SIZE];
    brd_settings::Values restored;
    const size_t length = nvs.isKey(SETTINGS_NVS_KEY) ?
        nvs.getBytesLength(SETTINGS_NVS_KEY) : 0U;
    if ((length == brd_settings::LEGACY_STORAGE_SIZE ||
         length == brd_settings::V3_STORAGE_SIZE || length == sizeof(blob)) &&
        nvs.getBytes(SETTINGS_NVS_KEY, blob, length) == length &&
        brd_settings::decode_storage(blob, length, RPM_VALID_MAX, restored)) {
        g_model.restore(restored, true);
    }
    /* 無資料或資料錯誤使用 cfg 預設值；不自動覆寫無法辨識的 blob。 */
    nvs.end();
}
const brd_settings::Values &brd_settings_get(void) { return g_model.active(); }
const brd_settings::Manager &brd_settings_model(void) { return g_model; }
brd_settings::Status brd_settings_process_request(const uint8_t *data, size_t length,
                                                  uint8_t out[brd_settings::RESPONSE_SIZE]) {
    /* 主 loop 再檢查一次；入列後若量測開始，修改直接 BUSY，不延後執行。 */
    bool allowed = brd_battery_measurement_allowed() && brd_measurement_modifications_allowed();
    return brd_settings::handle_request(g_model, data, length, allowed, out);
}
void brd_settings_discard_draft(void) {
    /* 斷線只撤銷未保存草稿；已接受 SAVE 的請求不撤銷。 */
    g_discard_after_save = g_model.discard_staged() == brd_settings::BUSY;
}
void brd_settings_update(void) {
    if (!g_model.pending() || !brd_battery_measurement_allowed()) { return; }
    uint32_t now_ms = brd_millis();
    if (g_write_attempted &&
        static_cast<uint32_t>(now_ms - g_last_write_attempt_ms) < SETTINGS_WRITE_INTERVAL_MS) {
        return;
    }
    /* 在同一個 critical section 確認安全狀態/空佇列並暫停捕捉。 */
    if (!brd_measurement_pause_for_settings()) { return; }
    g_write_attempted = true;
    g_last_write_attempt_ms = now_ms;
    uint8_t blob[brd_settings::STORAGE_SIZE];
    uint8_t check[brd_settings::STORAGE_SIZE];
    brd_settings::encode_storage(g_model.pending_values(), blob);
    BrdNvs nvs;
    bool success = nvs.begin(SETTINGS_NVS_NAMESPACE, false);
    if (success) {
        success = nvs.putBytes(SETTINGS_NVS_KEY, blob, sizeof(blob)) == sizeof(blob) &&
                  nvs.getBytesLength(SETTINGS_NVS_KEY) == sizeof(blob) &&
                  nvs.getBytes(SETTINGS_NVS_KEY, check, sizeof(check)) == sizeof(check) &&
                  memcmp(blob, check, sizeof(blob)) == 0;
        nvs.end();
    }
    g_model.complete_save(success);
    if (g_discard_after_save) {
        /* 失敗也不能讓新連線取得舊連線的未成功草稿。 */
        (void)g_model.discard_staged();
        g_discard_after_save = false;
    }
    brd_measurement_resume_after_settings(success);
    brd_settings::make_response(g_model, brd_settings::CMD_SAVE, g_model.save_sequence(),
                               0U, g_model.last_save_status(), g_completion);
    g_completion_pending = true;
    if (success && brd_settings_bluetooth_disabled(brd_io_is_charging())) {
        /* 新設定要求關閉 BLE：先保留一小段時間送出保存結果，再關閉。 */
        g_close_grace_active = true;
        g_close_grace_start_ms = brd_millis();
    }
}
bool brd_settings_take_completion(uint8_t out[brd_settings::RESPONSE_SIZE]) {
    if (!g_completion_pending) { return false; }
    memcpy(out, g_completion, sizeof(g_completion));
    g_completion_pending = false;
    return true;
}
bool brd_settings_completion_pending(void) { return g_completion_pending; }
bool brd_settings_bluetooth_disabled(bool charging) {
    const brd_settings::Values &active = g_model.active();
    return active.bluetooth_disabled != 0U || (charging && active.charging_ble_off != 0U);
}
bool brd_settings_bluetooth_allowed(bool charging) {
    if (!brd_settings_bluetooth_disabled(charging)) {
        g_close_grace_active = false;
        return true;
    }
    if (g_close_grace_active &&
        static_cast<uint32_t>(brd_millis() - g_close_grace_start_ms) < SETTINGS_BLE_CLOSE_GRACE_MS) {
        return true;
    }
    g_close_grace_active = false;
    return false;
}

/* 用於安全重新初始化 BLE，不操作 Settings 模型。 */
bool brd_settings_save_pending(void) { return g_model.pending(); }
