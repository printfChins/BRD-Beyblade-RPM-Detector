/*
    ESP-IDF 電源管理只用動態調頻，不用 light sleep。
    - 任務執行或中斷進入時，ESP-IDF 自動升到 max（80 MHz）；全部任務閒置才降到 min。
    - BLE 控制器在 modem sleep 醒著時自行持有 APB 80 MHz 鎖，事件之間才放開。
    - 本模組另持有 CPU_FREQ_MAX 鎖，READY / 採樣 / OTA 期間閒置也不降頻。
    I2C 用 XTAL 時脈、esp_timer 用 SYSTIMER，都不受降頻影響；
    ADC 單次讀取在主任務內忙等完成，讀取時已是 80 MHz。
*/
#include <esp_pm.h>

#include "brd_config.h"
#include "brd_power.h"

static esp_pm_lock_handle_t g_full_speed_lock = nullptr;
static bool g_scaling_enabled = false;
static bool g_full_speed_held = false;

void brd_power_begin(void) {
    if (g_scaling_enabled) {
        return;
    }
    /* 先建鎖：鎖建立失敗就不啟用調頻，READY 仍是固定 80 MHz。 */
    if (g_full_speed_lock == nullptr &&
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "brd_ready", &g_full_speed_lock) != ESP_OK) {
        g_full_speed_lock = nullptr;
        return;
    }
    esp_pm_config_t config = {};
    config.max_freq_mhz = CPU_MAX_FREQ_MHZ;
    config.min_freq_mhz = CPU_IDLE_FREQ_MHZ;
    config.light_sleep_enable = false;
    g_scaling_enabled = esp_pm_configure(&config) == ESP_OK;
}

void brd_power_set_full_speed(bool required) {
    if (!g_scaling_enabled || required == g_full_speed_held) {
        return;
    }
    const esp_err_t err = required ? esp_pm_lock_acquire(g_full_speed_lock) :
                                     esp_pm_lock_release(g_full_speed_lock);
    if (err == ESP_OK) {
        g_full_speed_held = required;
    }
}
