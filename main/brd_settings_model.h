/*
    裝置設定的 RAM 草稿、保存狀態與固定長度 BLE / NVS 編碼。
    本檔不依賴 ESP-IDF，所有操作由主 loop 執行。
*/
#ifndef BRD_SETTINGS_MODEL_H
#define BRD_SETTINGS_MODEL_H
#include <stddef.h>
#include <stdint.h>
/* 與充電驅動共用容量檔位。 */
#include "brd_battery_capacity.h"

namespace brd_settings {
constexpr size_t REQUEST_SIZE = 8U;
constexpr size_t RESPONSE_SIZE = 20U;
/* NVS 格式 v4 為 24 bytes；仍可讀取 v1/v2 的 16 bytes 與 v3 的 20 bytes。 */
constexpr size_t STORAGE_SIZE = 24U;
constexpr size_t LEGACY_STORAGE_SIZE = 16U;
constexpr size_t V3_STORAGE_SIZE = 20U;
enum Parameter : uint8_t {
    /* 0=LOAD、1=AUTO、2=TRIGGER。 */
    PARAM_MODE = 1U,
    PARAM_AUTO_MIN_RPM = 2U,
    PARAM_FINISH_PERCENT = 3U,
    PARAM_CHARGING_BLE_OFF = 4U,
    /* BLE SET ID=05，容量檔位定義於 brd_battery_capacity.h。 */
    PARAM_BATTERY_CAPACITY_MAH = 5U,
    /* 三種模式共用 HOLD 自鎖時間 (ms)。 */
    PARAM_HOLD_MS = 6U,
    /* 充電電流 mA 與左手 180° 旋轉 (0=原向, 1=反轉)。 */
    PARAM_CHARGE_CURRENT_MA = 7U,
    PARAM_OLED_ROTATION = 8U,
    /* 0=藍牙啟用、1=藍牙停用；停用後只能透過 USB 設定恢復。 */
    PARAM_BLUETOOTH_DISABLED = 9U
};
enum Command : uint8_t {
    CMD_GET = 1U, CMD_SET = 2U, CMD_SAVE = 3U,
    CMD_DEFAULTS = 4U, CMD_DISCARD = 5U
};
enum Status : uint8_t {
    OK = 0U, PENDING = 1U, SAVED = 2U,
    BAD_LENGTH = 3U, BAD_VERSION = 4U, BAD_COMMAND = 5U,
    BAD_PARAMETER = 6U, OUT_OF_RANGE = 7U, BUSY = 8U,
    FLASH_ERROR = 9U, BAD_MAGIC = 10U
};
struct Values {
    uint8_t mode;
    uint8_t charging_ble_off;
    uint8_t finish_percent;
    uint16_t auto_min_rpm;
    /* 欄位順序固定：後加欄位只能接在最後，既有聚合初始化不受影響。 */
    uint16_t battery_capacity_mah;
    uint16_t hold_ms;
    /* 初始化未提供時採原廠預設值。 */
    uint16_t charge_current_ma = 100U;
    uint8_t oled_rotation = 0U;
    uint8_t bluetooth_disabled = 0U;
};
bool equal(const Values &first, const Values &second);
bool valid(const Values &value, uint32_t rpm_limit);
void encode_storage(const Values &value, uint8_t out[STORAGE_SIZE]);
bool decode_storage(const uint8_t *data, size_t length, uint32_t rpm_limit, Values &out);

class Manager {
public:
    Manager(const Values &defaults, uint32_t rpm_limit);
    const Values &active() const;
    const Values &staged() const;
    const Values &pending_values() const;
    void restore(const Values &value, bool storage_valid);
    Status stage(uint8_t parameter, uint32_t value);
    Status stage_defaults();
    Status discard_staged();
    Status request_save(uint8_t sequence);
    void complete_save(bool success);
    bool pending() const;
    bool dirty() const;
    bool storage_fault() const;
    uint8_t save_sequence() const;
    Status last_save_status() const;
    uint16_t revision() const;
private:
    Values defaults_, active_, staged_, pending_values_;
    uint32_t rpm_limit_;
    uint16_t revision_;
    uint8_t save_sequence_;
    Status last_save_status_;
    bool pending_, storage_valid_;
};

void make_response(const Manager &model, uint8_t command, uint8_t sequence,
                   uint8_t parameter, Status status, uint8_t out[RESPONSE_SIZE]);
Status handle_request(Manager &model, const uint8_t *data, size_t length,
                      bool modification_allowed, uint8_t out[RESPONSE_SIZE]);
} // namespace brd_settings
#endif
