/* BPX 硬體腳位、BLE UUID、NVS 鍵與編譯期參數（ESP32-C3、128x32 OLED）。 */
#ifndef BRD_CONFIG_H
#define BRD_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include <sdkconfig.h>
#include <esp_idf_version.h>
#include <hal/adc_types.h>
#include <hal/gpio_types.h>
/* 電池容量檔位的唯一常數來源。 */
#include "brd_battery_capacity.h"
/* HOLD 上下限。 */
#include "brd_hold_limits.h"

#if !defined(CONFIG_IDF_TARGET_ESP32C3)
#error "Select the esp32c3 ESP-IDF target."
#endif
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
#error "This project requires ESP-IDF 5.3 or newer."
#endif

#ifndef PROJECT_FIRMWARE_VERSION
#error "PROJECT_FIRMWARE_VERSION comes from version.txt via main/CMakeLists.txt."
#endif

/* GPIO 電位。 */
#define LOW                               0
#define HIGH                              1

#define PROJECT_FULL_NAME                 "Beyblade RPM Detector BattlePassX"
#define PROJECT_SHORT_NAME                "BRD"
#define PROJECT_VERSION                   "BPX " PROJECT_FIRMWARE_VERSION
#define PROJECT_BOOT_NAME                 "BRD BPX"
#define PROJECT_BOOT_VERSION              "FW VER " PROJECT_FIRMWARE_VERSION
/*
    動態調頻（DFS）：
    - READY / 轉動採樣期間鎖定 80 MHz，RPM ISR 時間戳與量測前同條件。
    - 其餘時間 CPU 閒置即降到 CPU_IDLE_FREQ_MHZ；任務執行時回 80 MHz。
    - BLE 控制器依 modem sleep 自行持有 APB 80 MHz 鎖：廣播 / 連線事件前喚醒升頻，
      事件之間釋放。低功耗時脈用主晶振，連線時序精度與未調頻時相同。
    - 不啟用 light sleep。
    10 MHz = 40 MHz XTAL / 4，PLL 不關閉，升回 80 MHz 只切換時脈來源。
*/
#define CPU_MAX_FREQ_MHZ                  80U
#define CPU_IDLE_FREQ_MHZ                 10U
static_assert(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ == CPU_MAX_FREQ_MHZ, "Set the CPU to 80 MHz in sdkconfig.");
static_assert(CPU_IDLE_FREQ_MHZ == 10U || CPU_IDLE_FREQ_MHZ == 20U || CPU_IDLE_FREQ_MHZ == 40U,
              "Idle CPU frequency must be 40 MHz XTAL divided by 1, 2 or 4.");
#if !defined(CONFIG_PM_ENABLE)
#error "Enable CONFIG_PM_ENABLE (see sdkconfig.defaults) for dynamic frequency scaling."
#endif
#if !defined(CONFIG_BT_CTRL_MODEM_SLEEP) || !defined(CONFIG_BT_CTRL_LPCLK_SEL_MAIN_XTAL)
#error "Enable BLE modem sleep with the main XTAL low-power clock (see sdkconfig.defaults)."
#endif
#define MAIN_LOOP_DELAY_MS                1UL

/* 預設名稱固定，BLE 更名後以 NVS 有效名稱優先。 */
#define BBP_DEVICE_NAME_DEFAULT           "BEYBLADE_TOOL01"
/* 避免傳統 ATT MTU 23 下單包寫入長度超過 20 bytes。 */
#define BBP_DEVICE_NAME_MAX_LENGTH        20U
#define BBP_IDENTITY_NVS_NAMESPACE        "brd_identity"
#define BBP_IDENTITY_NVS_KEY              "name_v1"
#define BBP_SERVICE_UUID                  "55c40000-f8eb-11ec-b939-0242ac120002"
#define BBP_CHARACTERISTIC_UUID           "55c4f002-f8eb-11ec-b939-0242ac120002"
#define BBP_TX_POWER_DBM                  6U
#define BBP_COMMAND_QUEUE_SIZE            32U
#define BBP_NOTIFY_INTERVAL_MS            10UL
/* Notify 失敗時每 100ms 最多重試一包，不主動斷線。 */
#define BBP_NOTIFY_RETRY_INTERVAL_MS      100UL
#define BBP_NOTIFY_TIMEOUT_MS             1500UL
#define BBP_RETRY_INTERVAL_MS             1000UL
/*
    預設為已實測可用的主動通知流程。
    1: 訂閱後、LOAD 改變送 A0，發射紀錄完成送 B0~B7 / 70~73。
       A0 bit2 表示去抖後的 LOAD。
    0: 嚴格依 battlepass-emulation.md，僅回覆 0x51 / 0x74；
       bit2 仍表示有效轉動至結果發布前，不表示靜態 LOAD。
*/
#ifndef BBP_COMPAT_AUTONOTIFY
#define BBP_COMPAT_AUTONOTIFY              1
#endif
#define BBP_SUBSCRIBE_SETTLE_MS            100UL
static_assert(BBP_COMPAT_AUTONOTIFY == 0 || BBP_COMPAT_AUTONOTIFY == 1,
              "BBP compatibility mode must be 0 or 1.");
/* 曲線在停止採樣後才建立，不額外等待。 */
#define BBP_PUBLISH_MIN_DELAY_US          0UL
/* BRD 鋰電池 SOC 門檻，非聲稱已確認原廠 AAA 門檻。 */
#define BBP_BATTERY_WARNING_PERCENT       20U
#define BBP_BATTERY_CRITICAL_PERCENT      5U
/* BRD 設定 API 獨立於既有 BBP 封包；下列為編譯期結構參數。 */
#define SETTINGS_SERVICE_UUID            "c7570001-9040-4c7b-87b1-086ef858ace7"
/* OTA 服務，獨立於 BBP 與設定服務。 */
#define OTA_SERVICE_UUID                 "c7570010-9040-4c7b-87b1-086ef858ace7"
#define OTA_CONTROL_UUID                 "c7570011-9040-4c7b-87b1-086ef858ace7"
#define OTA_DATA_UUID                    "c7570012-9040-4c7b-87b1-086ef858ace7"
#define OTA_STATUS_UUID                  "c7570013-9040-4c7b-87b1-086ef858ace7"
/* 唯讀產品型號（OTA 映像標記）與韌體版本，供網頁在連線後辨識裝置。 */
#define OTA_TARGET_UUID                  "c7570014-9040-4c7b-87b1-086ef858ace7"
#define OTA_VERSION_UUID                 "c7570015-9040-4c7b-87b1-086ef858ace7"
#define OTA_MIN_BATTERY_PERCENT          20U
/* 8 筆 burst + 控制命令的接收緩衝，滿列不覆寫。 */
#define OTA_COMMAND_QUEUE_SIZE           32U
/* 實際 GATT Payload 仍由協商後 MTU 決定。 */
#define OTA_PREFERRED_MTU                 247U
#define OTA_RESTART_DELAY_MS             5000UL
#define SETTINGS_REQUEST_UUID            "c7570002-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_RESPONSE_UUID           "c7570003-9040-4c7b-87b1-086ef858ace7"
/* 1-byte 顯示頁面 characteristic，獨立於設定封包與 NVS。 */
#define SETTINGS_DISPLAY_PAGE_UUID       "c7570004-9040-4c7b-87b1-086ef858ace7"
/* 額外 READ 特徵，與 8/20 bytes 設定封包分開。 */
#define SETTINGS_FW_VERSION_UUID         "c7570005-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_DEVICE_NAME_UUID        "c7570006-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_DEVICE_NAME_STATUS_UUID "c7570007-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_BATTERY_CAPACITY_UUID   "c7570008-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_HOLD_DURATION_UUID      "c7570009-9040-4c7b-87b1-086ef858ace7"
/* 額外 READ 特徵；各包含 active/staged 16-bit 小端值。 */
#define SETTINGS_CHARGE_CURRENT_UUID     "c757000a-9040-4c7b-87b1-086ef858ace7"
#define SETTINGS_OLED_ROTATION_UUID      "c757000b-9040-4c7b-87b1-086ef858ace7"
/* 停用藍牙；經由藍牙讀取時生效值一定是 0，USB 設定才看得到 1。 */
#define SETTINGS_BLUETOOTH_DISABLED_UUID "c757000c-9040-4c7b-87b1-086ef858ace7"
#define BRD_DISPLAY_PAGE_MAIN            0U
#define BRD_DISPLAY_PAGE_IR_TEST         1U
/* IR TEST 觸發 HIGH 為實心。 */
#define IR_TEST_TRIGGER_LEVEL            HIGH
#define SETTINGS_COMMAND_QUEUE_SIZE       8U
#define SETTINGS_NVS_NAMESPACE            "brd_cfg"
#define SETTINGS_NVS_KEY                  "settings_v1"
#define SETTINGS_WRITE_INTERVAL_MS        1000UL
/* 儲存後需要關閉 BLE 時，先保留這段時間送出儲存結果。 */
#define SETTINGS_BLE_CLOSE_GRACE_MS       200UL
/* 預設停用充電關閉 BLE：0=充電時保留 BLE；1=充電時關閉 BLE。 */
#define BLE_OFF_WHILE_CHARGING            0U
/* USB 設定：草稿超過此時間沒有新命令就放棄，避免網頁關閉後佔住設定。 */
#define SETTINGS_USB_DRAFT_TIMEOUT_MS     6000UL
/* USB 回覆送不出去（主機未讀取）時，超過此時間丟棄，繼續接收新命令。 */
#define SETTINGS_USB_REPLY_TIMEOUT_MS     2000UL
/* 每輪主 loop 最多讀取的 USB 位元組數；瀏覽器一次只送一筆 23 bytes 的請求。 */
#define SETTINGS_USB_READ_LIMIT           256U
#define BBP_NVS_NAMESPACE                 "brd_bbp"
#define BBP_NVS_KEY                       "history_v1"
static_assert(BBP_COMMAND_QUEUE_SIZE > 0U && BBP_COMMAND_QUEUE_SIZE <= 256U,
              "Invalid BBP command queue size.");
static_assert(BBP_NOTIFY_RETRY_INTERVAL_MS >= BBP_NOTIFY_INTERVAL_MS &&
              BBP_NOTIFY_RETRY_INTERVAL_MS < 0x80000000UL,
              "Invalid BLE Notify retry interval.");
static_assert(BBP_NOTIFY_INTERVAL_MS > 0UL && BBP_NOTIFY_INTERVAL_MS < 40UL,
              "12 BBP pages must fit inside a 500ms poll interval.");
static_assert(BBP_PUBLISH_MIN_DELAY_US < 2000000UL,
              "Publish must fit inside OLED hold interval.");
static_assert(BBP_BATTERY_CRITICAL_PERCENT <= BBP_BATTERY_WARNING_PERCENT &&
              BBP_BATTERY_WARNING_PERCENT <= 100U, "Invalid BBP battery thresholds.");

/* RPM、LOAD 與 ADC 不啟用內部上下拉；充電 DET 例外使用上拉（見 brd_io.cpp）。 */
#define RPM_IR_GPIO                       3
/* GPIO3 僅捕捉下降緣，一圈僅觸發一次 RPM ISR。 */
#define RPM_IR_TRIGGER_EDGE               GPIO_INTR_NEGEDGE
#define LOAD_IR_GPIO                      1
#define LOAD_IR_TRIGGER_EDGE              GPIO_INTR_ANYEDGE
#define LOAD_ACTIVE_LEVEL                 HIGH
#define BATTERY_ADC_GPIO                  0
#define CHRG_DET_GPIO                     10
/* 充電 DET：LOW=充電、滿電高阻。 */
#define CHRG_ACTIVE_LEVEL                 LOW
#define STATUS_LED_GPIO                   8
#define STATUS_LED_INACTIVE_LEVEL         HIGH

/*
    電池量測：GPIO0 / A0，470k / 470k 分壓；12-bit、12 dB attenuation。
    每 1 秒單次讀取 ADC mV 並直接換算，供低電即時判斷。
    不加入平均或 IIR 濾波。
*/
#define BATTERY_ADC_RESOLUTION_BITS       12U
#define BATTERY_ADC_ATTENUATION           ADC_ATTEN_DB_12
#define BATTERY_DIVIDER_R_TOP_OHM         470000UL
#define BATTERY_DIVIDER_R_BOTTOM_OHM      470000UL
#define BATTERY_MIN_MV                   3460U /* 21 點放電曲線的 0% 電壓。 */
#define BATTERY_MAX_MV                   4200U
#define BATTERY_SAMPLE_INTERVAL_MS        1000UL
/*
    充電百分比依已保存生效的容量與 100 mA 估算電流計時。
    200 / 250 / 300 / 500 / 1000 mAh 對應每 1% 至少 72 / 90 / 108 / 180 / 360 秒。
*/
/* 出廠電池容量 300 mAh，用於無有效 NVS 設定及 DEFAULTS。 */
#define BATTERY_NOMINAL_CAPACITY_MAH      BATTERY_CAPACITY_300_MAH
#define BATTERY_CHARGE_CURRENT_MA         100U /* 出廠值；運行時改讀 NVS 的 charge_current_ma。 */
/* 3,600,000 ms/h 除以 100 後再乘容量，縮小 32-bit 中間值。 */
/* 此巨集以出廠電流計算，只供編譯期檢查與測試；運行時使用設定的充電電流。 */
#define BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(capacity_mah) \
    ((36000UL * (capacity_mah)) / BATTERY_CHARGE_CURRENT_MA)
#define BATTERY_CHARGE_DET_EXIT_CONFIRM_MS 3000UL
#define BATTERY_CALIBRATION_NUMERATOR     1000UL
#define BATTERY_CALIBRATION_DENOMINATOR   1000UL

/*
    低電鎖定門檻使用目前顯示的整數電量百分比。
    正常運作時: 電量 < 5% 立即鎖定，5% 不觸發。
    鎖定後: 電量 >= 10% 且通過恢復穩定時間才要求 MCU 軟體重啟。
    鎖定期間只保留 ADC、OLED 警示與必要的系統排程。
*/
/*
    原生 ADC 單次讀取，錯誤不寫入電壓與 SOC。
    從未取得有效值或有效資料已達 3 秒未更新: 暫停量測並顯示 ADC ERR。
    低電恢復: 每筆有效 SOC >= 10%，持續至少 3 秒才要求重啟。
    任一失敗、低於 10% 或取樣間隔超過 1.5 倍排程間隔，恢復計時歸零。
*/
#define BATTERY_ADC_STALE_TIMEOUT_MS      3000UL
#define BATTERY_RECOVER_STABLE_MS         3000UL
#define BATTERY_RECOVER_MAX_GAP_MS        (BATTERY_SAMPLE_INTERVAL_MS * 3UL / 2UL)
#define BATTERY_LOW_STOP_PERCENT          5U                                            // 低電保護百分比 5%
#define BATTERY_BOOT_MIN_PERCENT          8U                                            // 開機最小電量百分比 8%
#define BATTERY_RECOVER_PERCENT           10U                                           // 低電保護解除百分比 10%
#define BATTERY_LOW_LOOP_DELAY_MS         20UL
#define BATTERY_LOW_OLED_REFRESH_MS       1000UL

/*
    LOAD 去抖與 MAX 自鎖時間集中在同一區。
    去抖: 最後一次 LOAD 邊沿後，電位連續穩定的時間，單位 us。
    自鎖: MAX 完整畫面成功送出後至少保持的時間，單位 ms。
    OLED 故障時仍以量測完成時間作為解鎖備援，避免永久卡住。
    HOLD 2.5 秒後返回 WAIT LOAD，不清 MAX；必須真實 LOW 穩定去抖，
    再次 HIGH 穩定觸發 LOADED 才歸零，忽略 HOLD 期間全部歷史邊沿。
*/
/* 環形佇列保留一格，32 格可保存 31 個 LOAD 邊沿。 */
#define LOAD_ISR_QUEUE_SIZE              32U
#define LOAD_IR_DEBOUNCE_US             50000UL
/* 動態 HOLD 由設定模型讀取，此值只做原廠預設。 */
#define OLED_MAX_HOLD_MS                  HOLD_DEFAULT_MS
/* LOAD 發射完成後的 HOLD 預設時間。 */
#define LOAD_MAX_HOLD_MS                  HOLD_DEFAULT_MS

/*
    量測模式選擇。
    BRD_MEASUREMENT_MODE_LOAD:
        LOAD 穩定 HIGH 達去抖時間（預設 50 ms）後清零並啟動 RPM 檢測；RPM 開始後 LOAD 不參與發射判定。
        發射成功依即時 RPM <= MAX × 執行時百分比判定，等於門檻也結束。
    BRD_MEASUREMENT_MODE_AUTO:
        不使用 LOAD 作為開始 / 發射 / 歸零條件，只依 RPM 自動判定。
        AUTO_RPM_THRESHOLD 為唯一 RPM 門檻，目前設定 2000 RPM。
        有效發射: RPM 曾大於等於門檻，之後即時 RPM 嚴格低於 MAX 的設定百分比。
        有效歸零: RPM 小於門檻，之後無有效 RPM 持續至少 250 ms。
        達門檻後共用 RPM_ZERO_TIMEOUT_MS 的無脈衝歸零備援，立即封存有效結果。
    BRD_MEASUREMENT_MODE_TRIGGER:
        LOAD 穩定 HIGH 達去抖時間後歸零並啟用 1 次採樣（顯示 READY）；
        啟用後即使 LOAD 解除仍保持 READY，RPM 照常計算。
        有轉速即開始記錄，結束條件與 LOAD 相同（轉停或降到 MAX 結束百分比）；
        不設最低轉速門檻，結束即發布紀錄、進 HOLD 並取消這次啟用。
        HOLD 結束後不需先解除裝載：LOAD 仍 HIGH 去抖確認即重新 READY。
        READY 每滿 TRIGGER_READY_RECHECK_MS 複查一次去抖後的 LOAD：
        已解除則關閉 READY 回 WAIT LOAD；仍裝載則再保持一個週期。
        每次重新進入 READY 都重新計時；轉動採樣期間不計時。
*/
#define BRD_MEASUREMENT_MODE_LOAD         0U
#define BRD_MEASUREMENT_MODE_AUTO         1U
#define BRD_MEASUREMENT_MODE_TRIGGER      2U
#define TRIGGER_READY_RECHECK_MS          30000UL
#ifndef BRD_MEASUREMENT_MODE
#define BRD_MEASUREMENT_MODE              BRD_MEASUREMENT_MODE_TRIGGER
#endif
#define AUTO_RPM_THRESHOLD                2000U
#define AUTO_RESET_ZERO_MS                250UL

/* GPIO3 連續兩次 FALLING = 一圈，直接以原始時間間隔換算 RPM。 */
#define PULSES_PER_REV                    1UL
#define RPM_ISR_QUEUE_SIZE               128U
#define RPM_VALID_MAX                    60000UL
/* 無濾波原始週期 RAM（16384 筆 x 4 bytes = 64 KiB）。 */
#define RPM_RAW_CAPTURE_CAPACITY          16384U
/* BLE 曲線取量測起始的前 32 個有效週期，一圈一點；完成後才轉換。 */
#define RPM_BLE_CURVE_POINTS              32U
#define RPM_ZERO_TIMEOUT_MS              300UL
#define PRELAUNCH_IDLE_RESET_MS           3000UL
#define POST_LAUNCH_NO_RPM_TIMEOUT_MS      1200UL
/* 三種模式共用預設 30%；BLE API 可以修改為 1..100%。 */
#define POST_LAUNCH_FINISH_PERCENT        30U

/*
    直接使用 ESP-IDF I2C master，初始化禁止內部上拉。
    SDA/SCL 需要使用電路或 OLED 模組既有的外部上拉電阻。
    128x32 SSD1306、0x3C、400 kHz、原版 A0/C0 顯示方向。
*/
#define I2C_SDA_GPIO                      20
#define I2C_SCL_GPIO                      21
#define OLED_I2C_ADDRESS                  0x3CU
#define OLED_I2C_FREQUENCY_HZ             400000UL
#define OLED_I2C_TIMEOUT_MS               10
#define OLED_I2C_DATA_CHUNK_SIZE          16U
#define OLED_WIDTH                       128U
#define OLED_HEIGHT                      32U
#define OLED_UPDATE_INTERVAL_MS          100UL
#define OLED_BOOT_VERSION_DISPLAY_MS     1500UL
#define OLED_RETRY_INTERVAL_MS           1000UL

/* ADC、事件佇列及計時參數的編譯期檢查。 */
/* 預設容量使用共用驗證，並檢查五個檔位的計時間隔。 */
static_assert(brd_battery_capacity_is_supported(BATTERY_NOMINAL_CAPACITY_MAH),
              "Invalid default battery capacity.");
static_assert(BATTERY_CHARGE_CURRENT_MA > 0U,
              "Invalid charging compensation current.");
static_assert(BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_200_MAH) == 72000UL &&
              BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_250_MAH) == 90000UL &&
              BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_300_MAH) == 108000UL &&
              BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_500_MAH) == 180000UL &&
              BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_1000_MAH) == 360000UL,
              "Invalid battery charging compensation intervals.");
static_assert(BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_200_MAH) >= BATTERY_SAMPLE_INTERVAL_MS &&
              BATTERY_CHARGE_SOC_RISE_INTERVAL_MS(BATTERY_CAPACITY_1000_MAH) < 0x80000000UL,
              "Invalid charge compensation update interval.");
static_assert(BATTERY_CHARGE_DET_EXIT_CONFIRM_MS >= BATTERY_SAMPLE_INTERVAL_MS &&
              BATTERY_CHARGE_DET_EXIT_CONFIRM_MS < 0x80000000UL,
              "Invalid CHRG_DET exit confirmation interval.");
static_assert(BATTERY_ADC_RESOLUTION_BITS == 12U, "ESP32-C3 ADC requires 12-bit configuration.");
static_assert(BATTERY_ADC_STALE_TIMEOUT_MS > BATTERY_SAMPLE_INTERVAL_MS &&
              BATTERY_ADC_STALE_TIMEOUT_MS < 0x80000000UL, "Invalid ADC stale timeout.");
static_assert(BATTERY_RECOVER_STABLE_MS > 0UL && BATTERY_RECOVER_STABLE_MS < 0x80000000UL,
              "Invalid battery recovery duration.");
static_assert(BATTERY_SAMPLE_INTERVAL_MS < 0x80000000UL / 3UL &&
              BATTERY_RECOVER_MAX_GAP_MS >= BATTERY_SAMPLE_INTERVAL_MS &&
              BATTERY_RECOVER_MAX_GAP_MS < BATTERY_ADC_STALE_TIMEOUT_MS, "Invalid recovery sample gap.");
static_assert(LOAD_ISR_QUEUE_SIZE >= 2U && LOAD_ISR_QUEUE_SIZE <= 256U,
              "LOAD queue size must be between 2 and 256.");
static_assert(BRD_MEASUREMENT_MODE == BRD_MEASUREMENT_MODE_LOAD ||
              BRD_MEASUREMENT_MODE == BRD_MEASUREMENT_MODE_AUTO ||
              BRD_MEASUREMENT_MODE == BRD_MEASUREMENT_MODE_TRIGGER,
              "Invalid BRD measurement mode.");
static_assert(TRIGGER_READY_RECHECK_MS > LOAD_IR_DEBOUNCE_US / 1000UL &&
              TRIGGER_READY_RECHECK_MS < 0x80000000UL, "Invalid TRIGGER READY recheck interval.");
static_assert(AUTO_RPM_THRESHOLD > 0U && AUTO_RPM_THRESHOLD < RPM_VALID_MAX,
              "Invalid AUTO RPM threshold.");
static_assert(AUTO_RESET_ZERO_MS > 0UL &&
              AUTO_RESET_ZERO_MS < 0x80000000UL / 1000UL,
              "Invalid AUTO zero timing.");
static_assert(RPM_ZERO_TIMEOUT_MS > 0UL && RPM_ZERO_TIMEOUT_MS < 0x80000000UL / 1000UL,
              "Invalid RPM zero timeout.");
static_assert(PRELAUNCH_IDLE_RESET_MS >= RPM_ZERO_TIMEOUT_MS &&
              PRELAUNCH_IDLE_RESET_MS < 0x80000000UL / 1000UL, "Invalid prelaunch idle timeout.");
static_assert(POST_LAUNCH_NO_RPM_TIMEOUT_MS > 0UL &&
              POST_LAUNCH_NO_RPM_TIMEOUT_MS < 0x80000000UL / 1000UL, "Invalid launch timeout.");
static_assert(BATTERY_DIVIDER_R_BOTTOM_OHM > 0UL, "Battery divider denominator must be positive.");
static_assert(BATTERY_CALIBRATION_DENOMINATOR > 0UL, "Battery calibration denominator must be positive.");
static_assert(BATTERY_SAMPLE_INTERVAL_MS > 0UL && BATTERY_SAMPLE_INTERVAL_MS < 0x80000000UL,
              "Invalid battery sample interval.");
static_assert(BATTERY_LOW_STOP_PERCENT > 0U &&
              BATTERY_LOW_STOP_PERCENT < BATTERY_RECOVER_PERCENT &&
              BATTERY_RECOVER_PERCENT <= 100U,
              "Runtime battery thresholds must satisfy 0 < stop < recover <= 100.");
static_assert(BATTERY_BOOT_MIN_PERCENT > BATTERY_LOW_STOP_PERCENT &&
              BATTERY_BOOT_MIN_PERCENT < 100U,
              "Boot battery threshold must satisfy stop < boot < 100.");
static_assert(BATTERY_LOW_LOOP_DELAY_MS > 0UL && BATTERY_LOW_LOOP_DELAY_MS <= 1000UL,
              "Invalid low battery loop delay.");
static_assert(BATTERY_LOW_OLED_REFRESH_MS > 0UL && BATTERY_LOW_OLED_REFRESH_MS < 0x80000000UL,
              "Invalid low battery OLED refresh interval.");
static_assert(RPM_IR_TRIGGER_EDGE == GPIO_INTR_NEGEDGE, "RPM must use falling edge only.");
static_assert(PULSES_PER_REV == 1UL, "Each same-polarity interval must equal one revolution.");
static_assert(RPM_ISR_QUEUE_SIZE >= 2U && RPM_ISR_QUEUE_SIZE <= 256U,
              "RPM queue size must be between 2 and 256.");
static_assert(RPM_VALID_MAX > 0UL && RPM_VALID_MAX <= 65535UL, "Invalid RPM limit.");
static_assert(RPM_RAW_CAPTURE_CAPACITY >= RPM_BLE_CURVE_POINTS,
              "Raw RPM capture capacity must cover the BLE curve.");
static_assert(POST_LAUNCH_FINISH_PERCENT > 0U && POST_LAUNCH_FINISH_PERCENT <= 100U,
              "Invalid finish percentage.");
static_assert(LOAD_IR_DEBOUNCE_US >= 10000UL && LOAD_IR_DEBOUNCE_US < 0x80000000UL,
              "LOAD state must remain unchanged for at least 10 ms.");
static_assert(LOAD_MAX_HOLD_MS == OLED_MAX_HOLD_MS, "Default HOLD must match for all modes.");
static_assert(OLED_MAX_HOLD_MS >= HOLD_MIN_MS && OLED_MAX_HOLD_MS <= HOLD_MAX_MS,
              "Default HOLD must be in BLE setting range.");
static_assert(OLED_MAX_HOLD_MS >= 2000UL && OLED_MAX_HOLD_MS < 0x80000000UL,
              "MAX display hold must be at least 2000 ms.");
static_assert(OLED_I2C_DATA_CHUNK_SIZE > 0U && OLED_I2C_DATA_CHUNK_SIZE <= 128U,
              "Invalid OLED I2C chunk size.");

/* 設定 API 結構參數檢查。 */
static_assert(BLE_OFF_WHILE_CHARGING <= 1U, "Charging BLE policy must be 0 or 1.");
static_assert(SETTINGS_COMMAND_QUEUE_SIZE > 0U && SETTINGS_COMMAND_QUEUE_SIZE <= 32U,
              "Invalid settings command queue size.");

#endif
