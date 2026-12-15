/*
 * BBP 周邊端：callback 只入列；主 loop 建立一致快照，逐頁通知。ISR 不寫 BLE 或 NVS。
 * 支援只訂閱通知的上位機，主動送出訂閱、LOAD 與結果事件。
 */
#include <esp_mac.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "brd_battery.h"
#include "brd_bbp.h"
#include "brd_bbp_session.h"
#include "brd_ble_transport.h"
#include "brd_config.h"
#include "brd_measurement.h"
/* 設定 API 與充電 BLE 策略。 */
#include "brd_io.h"
#include "brd_settings.h"
#include "brd_settings_ble.h"
/* OTA 與其他服務共用單一 GATT Server。 */
#include "brd_ota.h"
/* 預設/自訂 BLE 名稱及延後更新廣播。 */
#include "brd_ble_identity.h"
#include "brd_nvs.h"
#include "brd_time.h"

struct bbp_command_t {
    uint32_t generation;
    uint16_t handle;
    uint8_t command;
};
struct bbp_link_t {
    uint32_t generation;
    uint16_t handle;
    bool connected, subscribed;
};
static portMUX_TYPE g_link_mux = portMUX_INITIALIZER_UNLOCKED;
static bbp_link_t g_link = {0U, brd_ble::NoConnection, false, false};
static brd_bbp_diagnostics_t g_diagnostics = {};
static StaticQueue_t g_command_queue_control;
static uint8_t g_command_queue_storage[BBP_COMMAND_QUEUE_SIZE * sizeof(bbp_command_t)];
static QueueHandle_t g_command_queue = nullptr;
static brd_ble::Server *g_server = nullptr;
static brd_ble::Characteristic *g_characteristic = nullptr;
static bool g_started = false;
static bool g_accept_connections = false;
static bool g_storage_loaded = false;
/* RAM 歷史可用與否，和 NVS 既有資料是否允許覆寫分開判斷。 */
static bool g_storage_read_only = false;
static uint32_t g_last_start_attempt_ms = 0U;
static bool g_start_attempted = false;
static uint32_t g_last_advertise_attempt_ms = 0U;
static uint32_t g_last_storage_attempt_ms = 0U;
/* BBP 封包內的 6-byte 硬體 UID，與自訂廣播名稱無關。 */
static uint8_t g_uid[6] = {};
static brd_bbp::Session g_session;
static uint8_t g_storage[brd_bbp::STORAGE_SIZE];
static uint8_t g_tx_pages[brd_bbp::PAGE_COUNT][brd_bbp::PACKET_SIZE];
static uint8_t g_tx_count = 0U, g_tx_index = 0U;
static uint32_t g_tx_generation = 0U, g_last_tx_ms = 0U;
/* Notify 發送失敗後保留原頁、延後 100ms 再試。 */
static bool g_tx_retry_pending = false;
/* 主動事件只由 loop 排程，與命令回覆共用同一組傳輸快照。 */
static uint32_t g_link_generation_seen = UINT32_MAX;
static uint32_t g_subscribe_ms = 0U;
static bool g_auto_a0_pending = false, g_auto_dump_pending = false;
static bool g_last_loaded = false;

static void increment_diagnostic(uint32_t &counter) {
    portENTER_CRITICAL(&g_link_mux);
    if (counter != UINT32_MAX) {
        counter++;
    }
    portEXIT_CRITICAL(&g_link_mux);
}
static bbp_link_t link_snapshot(void) {
    portENTER_CRITICAL(&g_link_mux);
    bbp_link_t value = g_link;
    portEXIT_CRITICAL(&g_link_mux);
    return value;
}
class BbpServerCallbacks : public brd_ble::ServerCallbacks {
    void onConnect(brd_ble::Server *server, const brd_ble::Connection &info) override {
        bool reject;
        portENTER_CRITICAL(&g_link_mux);
        reject = !g_accept_connections || g_link.connected;
        if (!reject) {
            g_link.generation++;
            g_link.handle = info.handle;
            g_link.connected = true;
            g_link.subscribed = false;
        }
        portEXIT_CRITICAL(&g_link_mux);
        if (reject) {
            server->disconnect(info.handle);
        } else {
            /* 只有已接受的連線才交給設定服務。 */
            brd_settings_ble_connected(info.handle);
            brd_ota_connected(info.handle);
        }
    }
    void onDisconnect(brd_ble::Server *, const brd_ble::Connection &info, int reason) override {
        brd_settings_ble_disconnected(info.handle);
        brd_ota_disconnected(info.handle);
        portENTER_CRITICAL(&g_link_mux);
        if (g_link.handle == info.handle) {
            /* 只記錄實際 GAP 斷線，不輸出序列埠除錯。 */
            if (g_diagnostics.disconnect_events != UINT32_MAX) { g_diagnostics.disconnect_events++; }
            g_diagnostics.last_disconnect_reason = reason;
            g_link.generation++;
            g_link.handle = brd_ble::NoConnection;
            g_link.connected = g_link.subscribed = false;
        }
        portEXIT_CRITICAL(&g_link_mux);
    }
};
class BbpCharacteristicCallbacks : public brd_ble::CharacteristicCallbacks {
    void onSubscribe(brd_ble::Characteristic *, const brd_ble::Connection &info, uint16_t value) override {
        portENTER_CRITICAL(&g_link_mux);
        if (g_link.connected && g_link.handle == info.handle) {
            bool subscribed = (value & 1U) != 0U;
            if (g_link.subscribed != subscribed) {
                /* 世代隔離避免新訂閱收到舊傳輸後半段。 */
                g_link.generation++;
                g_link.subscribed = subscribed;
            }
        }
        portEXIT_CRITICAL(&g_link_mux);
    }
    void onWrite(brd_ble::Characteristic *, const brd_ble::Connection &info, const uint8_t *value,
                 size_t length) override {
        if (length != 1U) {
            increment_diagnostic(g_diagnostics.invalid_commands);
            return;
        }
        bbp_link_t link = link_snapshot();
        if (!link.connected || link.handle != info.handle) {
            return;
        }
        uint8_t command = value[0];
        if (command != 0x51U && command != 0x74U && command != 0x75U && command != 0x61U) {
            increment_diagnostic(g_diagnostics.unknown_commands);
            return;
        }
        if ((command == 0x51U || command == 0x74U) && !link.subscribed) {
            increment_diagnostic(g_diagnostics.invalid_commands);
            return;
        }
        /* 量測中保留 0x51 / 0x74 查詢；0x75 清除紀錄直接拒絕。 */
        if (command == 0x75U && !brd_measurement_modifications_allowed()) {
            increment_diagnostic(g_diagnostics.invalid_commands);
            return;
        }
        bbp_command_t request = {link.generation, link.handle, command};
        if (xQueueSend(g_command_queue, &request, 0) != pdTRUE) {
            /* 僅拒絕這筆超額命令，保留連線及先前命令。 */
            increment_diagnostic(g_diagnostics.command_queue_overflows);
        }
    }
};
static BbpServerCallbacks g_server_callbacks;
static BbpCharacteristicCallbacks g_characteristic_callbacks;

/* 不刪除／覆寫無法解碼的歷史，也不讓它阻止 BLE 與本機量測。 */
static void set_storage_read_only(bool read_only) {
    g_storage_read_only = read_only;
    portENTER_CRITICAL(&g_link_mux);
    g_diagnostics.storage_read_only = read_only;
    portEXIT_CRITICAL(&g_link_mux);
}
static bool use_volatile_storage(void) {
    increment_diagnostic(g_diagnostics.storage_failures);
    brd_bbp::State empty;
    brd_bbp::clear(empty);
    g_session.restore(empty);
    set_storage_read_only(true);
    g_storage_loaded = true;
    return true;
}
static bool load_storage(void) {
    if (g_storage_loaded) {
        return true;
    }
    BrdNvs nvs;
    if (!nvs.begin(BBP_NVS_NAMESPACE, false)) {
        return use_volatile_storage();
    }
    if (nvs.isKey(BBP_NVS_KEY)) {
        brd_bbp::State restored;
        size_t length = nvs.getBytesLength(BBP_NVS_KEY);
        if (length != sizeof(g_storage) ||
            nvs.getBytes(BBP_NVS_KEY, g_storage, sizeof(g_storage)) != sizeof(g_storage) ||
            !brd_bbp::decode_storage(g_storage, sizeof(g_storage), restored)) {
            /* 短讀、CRC、版本或長度錯誤：保留原 blob，改用 RAM。 */
            nvs.end();
            return use_volatile_storage();
        }
        g_session.restore(restored);
    }
    nvs.end();
    /* 正常歷史可保存；讀取失敗已由 RAM 備援獨立處理。 */
    set_storage_read_only(false);
    g_storage_loaded = true;
    return true;
}
static void save_storage(uint32_t now_ms, bool allowed) {
    if (!g_storage_loaded || g_storage_read_only || !allowed || !g_session.dirty() ||
        static_cast<uint32_t>(now_ms - g_last_storage_attempt_ms) < BBP_RETRY_INTERVAL_MS) {
        return;
    }
    g_last_storage_attempt_ms = now_ms;
    /* Flash 保存前確認空 GPIO 佇列，暫停捕捉，避免與新一輪 RPM 重疊。 */
    if (!brd_measurement_pause_for_settings()) { return; }
    brd_bbp::encode_storage(g_session.state(), g_storage);
    BrdNvs nvs;
    if (!nvs.begin(BBP_NVS_NAMESPACE, false)) {
        increment_diagnostic(g_diagnostics.storage_failures);
        brd_measurement_resume_after_settings(false);
        return;
    }
    /* 單一版本化 blob，NVS commit 加上 CRC，不儲存 struct padding。 */
    if (nvs.putBytes(BBP_NVS_KEY, g_storage, sizeof(g_storage)) == sizeof(g_storage)) {
        g_session.mark_saved();
    } else {
        increment_diagnostic(g_diagnostics.storage_failures);
    }
    nvs.end();
    brd_measurement_resume_after_settings(false);
}
bool brd_bbp_begin(void) {
    if (g_started) {
        return true;
    }
    if (!brd_battery_measurement_allowed()) {
        return false;
    }
    /* 充電停用 BLE 時仍載入本機歷史，量測/曲線不依賴無線啟動。 */
    if (!load_storage()) { return false; }
    if (!brd_settings_bluetooth_allowed(brd_io_is_charging())) { return false; }
    uint32_t now_ms = brd_millis();
    if (g_start_attempted &&
        static_cast<uint32_t>(now_ms - g_last_start_attempt_ms) < BBP_RETRY_INTERVAL_MS) {
        return false;
    }
    g_start_attempted = true;
    g_last_start_attempt_ms = now_ms;
    if (g_command_queue == nullptr) {
        g_command_queue = xQueueCreateStatic(BBP_COMMAND_QUEUE_SIZE, sizeof(bbp_command_t),
                                             g_command_queue_storage, &g_command_queue_control);
    }
    if (g_command_queue == nullptr || esp_efuse_mac_get_default(g_uid) != ESP_OK) {
        increment_diagnostic(g_diagnostics.init_failures);
        return false;
    }
    xQueueReset(g_command_queue);
    /* 使用 NVS 自訂名稱，尚未設定則固定 BEYBLADE_TOOL01。 */
    g_server = &brd_ble::server();
    /* 本機 ATT MTU 偏好 247；對端不支援時仍以實際 MTU 分包。 */
    if (!g_server->initialize(brd_ble_identity_active_name(), OTA_PREFERRED_MTU)) {
        increment_diagnostic(g_diagnostics.init_failures);
        brd_bbp_stop();
        return false;
    }
    g_server->setCallbacks(&g_server_callbacks);
    brd_ble::Service *service = g_server->createService(BBP_SERVICE_UUID);
    if (service != nullptr) {
        g_characteristic = service->createCharacteristic(BBP_CHARACTERISTIC_UUID,
            brd_ble::Notify | brd_ble::Write | brd_ble::WriteWithoutResponse, brd_bbp::PACKET_SIZE);
    }
    bool success = g_characteristic != nullptr;
    if (success) {
        g_characteristic->setCallbacks(&g_characteristic_callbacks);
        /* 先建立設定與 OTA 服務，再一起啟動 GATT；廣播只帶 BBP 服務 UUID。 */
        success = brd_settings_ble_create(g_server) && brd_ota_create(g_server) &&
                  g_server->start(BBP_SERVICE_UUID);
    }
    /* 協定堆疊同步時會重設控制器，發射功率須在啟動後套用。 */
    success = success && g_server->setPower(static_cast<int8_t>(BBP_TX_POWER_DBM));
    portENTER_CRITICAL(&g_link_mux);
    g_accept_connections = success;
    portEXIT_CRITICAL(&g_link_mux);
    if (!success || !g_server->startAdvertising()) {
        increment_diagnostic(g_diagnostics.init_failures);
        brd_bbp_stop();
        return false;
    }
    g_started = true;
    brd_ble_identity_clear_advertising_refresh();
    g_last_advertise_attempt_ms = now_ms;
    g_last_tx_ms = now_ms - BBP_NOTIFY_INTERVAL_MS;
    return true;
}
void brd_bbp_stop(void) {
    brd_ble::Server &server = brd_ble::server();
    if (!g_started && !server.initialized()) {
        g_server = nullptr;
        return;
    }
    /* 清除設定服務的舊連線入口，已接受的 SAVE 保留。 */
    brd_settings_ble_stop();
    /* 先中止 OTA / 釋放量測，再關閉 BLE 協定堆疊。 */
    brd_ota_stop();
    portENTER_CRITICAL(&g_link_mux);
    g_accept_connections = false;
    g_link.generation++;
    g_link.handle = brd_ble::NoConnection;
    g_link.connected = g_link.subscribed = false;
    portEXIT_CRITICAL(&g_link_mux);
    g_tx_count = g_tx_index = 0U;
    g_tx_retry_pending = false;
    g_auto_a0_pending = g_auto_dump_pending = false;
    g_link_generation_seen = UINT32_MAX;
    if (g_command_queue != nullptr) {
        xQueueReset(g_command_queue);
    }
    server.stop();
    g_started = false;
    g_server = nullptr;
    g_characteristic = nullptr;
}
/*
    更名只更新 GAP 名稱／Scan Response，保留 Server、服務與連線。
*/
static void refresh_advertising_name(uint32_t now_ms, bool allowed) {
    if (!allowed || !g_started || !brd_ble_identity_needs_advertising_refresh() ||
        link_snapshot().connected || brd_settings_save_pending() ||
        (!g_storage_read_only && g_session.dirty()) ||
        !brd_measurement_modifications_allowed() ||
        static_cast<uint32_t>(now_ms - g_last_advertise_attempt_ms) < BBP_RETRY_INTERVAL_MS) {
        return;
    }
    g_last_advertise_attempt_ms = now_ms;
    g_server->stopAdvertising();
    if (link_snapshot().connected) {
        return;
    }
    /* Scan Response 於下次 startAdvertising() 依 GAP 名稱重建。 */
    if (!g_server->setName(brd_ble_identity_active_name())) {
        increment_diagnostic(g_diagnostics.init_failures);
        return;
    }
    brd_ble_identity_clear_advertising_refresh();
    if (!link_snapshot().connected && !g_server->startAdvertising()) {
        /* 名稱已更新成功；一般重試路徑稍後再啟動廣播。 */
        increment_diagnostic(g_diagnostics.init_failures);
    }
}
/*
    命令與主動通知使用同一個封包建立入口。
    相容模式只以 LOAD 表示 A0 狀態，純輪詢模式保留文件的電量及轉動旗標。
*/
static void prepare_response(uint8_t command, const bbp_link_t &link) {
    uint8_t percent = brd_battery_get_percent();
    uint8_t raw = static_cast<uint8_t>((static_cast<uint16_t>(percent) * 250U + 50U) / 100U);
    uint8_t flags = BBP_COMPAT_AUTONOTIFY ? (g_last_loaded ? 0x04U : 0U) :
        g_session.flags(percent, BBP_BATTERY_WARNING_PERCENT, BBP_BATTERY_CRITICAL_PERCENT);
    g_tx_count = g_session.command(command, raw, g_uid, flags, g_tx_pages);
    g_tx_index = 0U;
    g_tx_generation = link.generation;
    g_tx_retry_pending = false;
    if (command == 0x51U) {
        g_auto_a0_pending = false;
    } else if (command == 0x74U) {
        g_auto_dump_pending = false;
    } else if (command == 0x75U) {
        /* 清除不能讓待送的舊結果在下一輪再次出現。 */
        g_auto_dump_pending = false;
    }
}
void brd_bbp_update(bool storage_allowed) {
    /* RPM 採樣期間不建立頁面、Notify 或執行 Flash 保存。 */
    if (brd_measurement_capture_active()) { return; }
    if (!g_storage_loaded) {
        return;
    }
    uint32_t now_ms = brd_millis();
    /* 沒有連線仍完成本地紀錄，發布不依賴手機輪詢。 */
    uint32_t previous_total = g_session.state().total;
    /* 曲線已在 HOLD 時完整凍結，發布前不需額外等待捕捉窗口。 */
    g_session.update(brd_micros(), BBP_PUBLISH_MIN_DELAY_US);
    bool published = previous_total != g_session.state().total;
    save_storage(now_ms, storage_allowed);
    refresh_advertising_name(now_ms, storage_allowed);
    if (!g_started) {
        return;
    }
    bbp_link_t link = link_snapshot();
    if (BBP_COMPAT_AUTONOTIFY) {
        bool loaded = brd_measurement_get_display().loaded;
        if (link.generation != g_link_generation_seen) {
            g_link_generation_seen = link.generation;
            g_subscribe_ms = now_ms;
            g_auto_a0_pending = link.connected && link.subscribed;
            g_auto_dump_pending = false;
            g_last_loaded = loaded;
        }
        if (link.connected && link.subscribed) {
            if (loaded != g_last_loaded) {
                g_auto_a0_pending = true;
            }
            if (published) {
                g_auto_dump_pending = true;
            }
        }
        g_last_loaded = loaded;
    }
    if (g_tx_count != 0U &&
        (!link.connected || !link.subscribed || link.generation != g_tx_generation)) {
        g_tx_count = g_tx_index = 0U;
    }
    if (!link.connected && !brd_ble_identity_needs_advertising_refresh() &&
        static_cast<uint32_t>(now_ms - g_last_advertise_attempt_ms) >= BBP_RETRY_INTERVAL_MS) {
        g_last_advertise_attempt_ms = now_ms;
        if (!g_server->isAdvertising() && !g_server->startAdvertising()) {
            increment_diagnostic(g_diagnostics.init_failures);
        }
    }
    if (g_tx_count == 0U) {
        bbp_command_t request;
        if (xQueueReceive(g_command_queue, &request, 0) == pdTRUE) {
            if (!link.connected || request.generation != link.generation || request.handle != link.handle) {
                return;
            }
            /* 入列後若量測開始，再次丟棄清除操作；查詢不受限制。 */
            if (request.command == 0x75U &&
                (!brd_measurement_modifications_allowed() || g_session.pending())) {
                increment_diagnostic(g_diagnostics.invalid_commands);
                return;
            }
            prepare_response(request.command, link);
            if (request.command == 0x75U) {
                /* 只有使用者明確清除，才解除壞歷史的覆寫保護。 */
                set_storage_read_only(false);
                g_last_storage_attempt_ms = now_ms - BBP_RETRY_INTERVAL_MS;
                save_storage(now_ms, storage_allowed);
            }
        }
    }
    /*
        無命令也能建立通知；12 頁未送完時不插入 A0 或新資料。
        訂閱後等待 100 ms，避免上位機的接收處理尚未準備好。
    */
    if (BBP_COMPAT_AUTONOTIFY && link.connected && link.subscribed &&
        static_cast<uint32_t>(now_ms - g_subscribe_ms) < BBP_SUBSCRIBE_SETTLE_MS) {
        return;
    }
    if (BBP_COMPAT_AUTONOTIFY && g_tx_count == 0U && link.connected && link.subscribed) {
        if (g_auto_a0_pending) {
            prepare_response(0x51U, link);
        } else if (g_auto_dump_pending) {
            prepare_response(0x74U, link);
        }
    }
    const uint32_t notify_interval = g_tx_retry_pending ?
        BBP_NOTIFY_RETRY_INTERVAL_MS : BBP_NOTIFY_INTERVAL_MS;
    if (g_tx_count == 0U ||
        static_cast<uint32_t>(now_ms - g_last_tx_ms) < notify_interval) {
        return;
    }
    link = link_snapshot();
    if (!link.connected || !link.subscribed || link.generation != g_tx_generation) {
        g_tx_count = 0U;
        return;
    }
    g_last_tx_ms = now_ms;
    if (g_characteristic->notify(g_tx_pages[g_tx_index], brd_bbp::PACKET_SIZE, link.handle)) {
        /* true 只是交給 BLE stack，不代表應用層 ACK。 */
        g_tx_retry_pending = false;
        g_tx_index++;
        if (g_tx_index == g_tx_count) {
            g_tx_count = 0U;
        }
    } else {
        increment_diagnostic(g_diagnostics.notify_failures);
        g_tx_retry_pending = true;
    }
}
/* 回報實際 BLE 啟動狀態，不修改充電策略或設定保存的回覆寬限時間。 */
bool brd_bbp_is_started(void) {
    return g_started;
}
bool brd_bbp_is_connected(void) {
    return link_snapshot().connected;
}
bool brd_bbp_prepare_restart(void) {
    /* 呼叫端已確認 >=10% 持續恢復穩定，才允許寫入並重啟。 */
    if (!g_storage_loaded || g_storage_read_only || !g_session.dirty()) {
        return true;
    }
    save_storage(brd_millis(), true);
    return !g_session.dirty();
}
bool brd_bbp_ota_ready(void) {
    /* 包含 600ms 發布延遲與 NVS 寫入重試期間。 */
    /* 唯讀備援不會永久阻擋 OTA；RAM 歷史會在重啟後消失。 */
    return g_storage_loaded && !g_session.pending() &&
           (g_storage_read_only || !g_session.dirty());
}
brd_bbp_diagnostics_t brd_bbp_get_diagnostics(void) {
    portENTER_CRITICAL(&g_link_mux);
    brd_bbp_diagnostics_t result = g_diagnostics;
    portEXIT_CRITICAL(&g_link_mux);
    return result;
}
void brd_bbp_capture_reset(void) {
    if (g_storage_loaded) {
        g_session.reset_capture();
    }
}
// 將本次參考邊沿的曲線寫入選擇傳遞給 Session。
void brd_bbp_capture_period(uint32_t period_us, uint32_t event_us, bool record_profile) {
    if (g_storage_loaded) {
        g_session.period(period_us, event_us, record_profile);
    }
}
// 傳遞發射標記，Session 不清除裝載後的拉轉曲線。
void brd_bbp_capture_launch(uint32_t launch_us) {
    if (g_storage_loaded) {
        g_session.launched(launch_us);
    }
}
void brd_bbp_capture_finish(void) {
    if (g_storage_loaded) {
        g_session.finish();
    }
}
void brd_bbp_capture_abort(void) {
    if (g_storage_loaded) {
        g_session.abort();
    }
}
