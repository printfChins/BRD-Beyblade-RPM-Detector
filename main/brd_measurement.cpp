/*
    GPIO3 僅使用 FALLING 中斷；每兩次下降緣形成一次完整旋轉週期。
    每筆非零原始週期直接換算即時 RPM 並持續更新 MAX，不做平滑或去噪。
    量測期間只寫原始週期至固定 RAM；HOLD 後按順序輸出「前 32 個有效週期，一圈一點」。
    LOAD 去抖、AUTO 最低轉速資格、無脈衝歸零、MAX HOLD、低電中止及時間回繞。
    [注意] 原始模式不抑制雜訊；硬體假下降緣會直接反映於 RPM/MAX。
*/
#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_intr_alloc.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <soc/gpio_struct.h>

#include "brd_time.h"

#include "brd_config.h"
#include "brd_bbp.h"
#include "brd_bbp_protocol.h"
#include "brd_measurement.h"
/* 四項參數讀取執行時設定，ISR 不存取設定模型。 */
#include "brd_settings.h"

struct input_edge_t {
    uint32_t time_us;
    int level;
};

static portMUX_TYPE g_input_mux = portMUX_INITIALIZER_UNLOCKED;
/* RPM ISR 只收時間戳記，不讀腳位電位或記錄邊沿極性。 */
static volatile uint32_t g_rpm_queue[RPM_ISR_QUEUE_SIZE];
static volatile input_edge_t g_load_queue[LOAD_ISR_QUEUE_SIZE];
static volatile uint16_t g_rpm_head = 0U;
static volatile uint16_t g_rpm_tail = 0U;
static volatile uint16_t g_load_head = 0U;
static volatile uint16_t g_load_tail = 0U;
static volatile bool g_rpm_overflow = false;
static volatile bool g_load_overflow = false;
static volatile bool g_input_capture = false;
static volatile int g_isr_load_level = LOW;

/* 固定 RAM 快照，不使用 heap，也不把陣列放在主迴圈堆疊。 */
static uint32_t g_rpm_batch[RPM_ISR_QUEUE_SIZE];
static input_edge_t g_load_batch[LOAD_ISR_QUEUE_SIZE];
static brd_measurement_diagnostics_t g_diagnostics = {};
static bool g_measurement_enabled = false;
/* BLE callback 只讀 critical-section 保護的修改窗口，不讀量測狀態機。 */
static bool g_modification_window = true;
static bool g_settings_paused = false;
static bool g_measurement_stopped = false;
static bool g_measurement_interrupts_attached = false;
static bool g_load_interrupt_attached = false;
static brd_state_t g_state = BRD_STATE_WAIT_LOAD;
static int g_load_raw = LOW;
static int g_load_stable = LOW;
static uint32_t g_load_candidate_us = 0UL;
/* Falling-to-Falling 唯一週期基準。 */
static bool g_period_valid = false;
static bool g_quiet_expired = true;
static uint32_t g_last_edge_us = 0UL;
static uint32_t g_last_activity_us = 0UL;
static uint32_t g_launch_us = 0UL;
static bool g_has_valid_rpm = false;
static uint16_t g_current_rpm = 0U;
static uint16_t g_max_rpm = 0U;
/*
    保存每筆原始 Falling-to-Falling 週期（單位：us），絕不在取樣中抽點、排序、濾波。
    ESP32-C3 無 PSRAM：最多保存 16384 筆（64 KiB）；超量由診斷計數反映，
    MAX/即時 RPM 仍持續計算。32 點 BLE 格式限制只在停止採樣後處理。
*/
static uint32_t g_raw_periods[RPM_RAW_CAPTURE_CAPACITY] = {};
static uint32_t g_raw_period_count = 0U;
static uint32_t g_max_period_us = 0U;
/* AUTO 達到執行時最低 RPM 後保存資格，共用百分比結束。 */
static bool g_auto_launch_candidate = false;
static bool g_show_max = false;
static uint16_t g_display_max = 0U;
static uint32_t g_display_generation = 0UL;
static bool g_max_lock = false;
/*
    LOAD 模式在發射完成後，要求 HOLD 結束後的真實 LOW 去抖。
    必須先確認解除裝載，再接受下一個 LOW -> HIGH；不得把舊 HIGH 當新裝載。
*/
static bool g_load_release_required = false;
static bool g_max_frame_seen = false;
static uint32_t g_max_lock_start_ms = 0UL;
/* TRIGGER READY 複查計時；重新進入 READY 時清除，於下一次 update 起算。 */
static bool g_ready_timer_active = false;
static uint32_t g_ready_timer_start_ms = 0UL;

static void increment_counter(uint32_t &value) {
    if (value != UINT32_MAX) {
        value++;
    }
}

static bool time_before(uint32_t first, uint32_t second) {
    /* 活躍事件與期限相隔小於 2^31 us，支援 micros 回繞。 */
    return (int32_t)(first - second) < 0;
}

/* LOAD 與 TRIGGER 都以 LOAD GPIO 作為開始條件；AUTO 不讀 LOAD。 */
static bool measurement_uses_load(void) {
    const uint8_t mode = brd_settings_get().mode;
    return mode == BRD_MEASUREMENT_MODE_LOAD || mode == BRD_MEASUREMENT_MODE_TRIGGER;
}

/* TRIGGER：裝載只負責啟用 1 次採樣，啟用後 LOAD 解除不取消 READY。 */
static bool measurement_is_trigger(void) {
    return brd_settings_get().mode == BRD_MEASUREMENT_MODE_TRIGGER;
}

/* WAIT / READY / 完成後 HOLD 可修改；SPINNING 不可修改。 */
static void update_modification_window(void) {
    bool allowed = !g_measurement_enabled || g_state == BRD_STATE_WAIT_LOAD ||
                   g_state == BRD_STATE_LOADED_READY;
    portENTER_CRITICAL(&g_input_mux);
    g_modification_window = allowed;
    portEXIT_CRITICAL(&g_input_mux);
}

static void IRAM_ATTR rpm_ir_isr(void *) {
    /* 唯一 FALLING ISR：只紀錄時間戳，不計算除法、不讀 GPIO、不處理 BLE。 */
    const uint32_t edge_us = static_cast<uint32_t>(esp_timer_get_time());
    portENTER_CRITICAL_ISR(&g_input_mux);
    if (g_input_capture) {
        const uint16_t next = static_cast<uint16_t>((g_rpm_head + 1U) % RPM_ISR_QUEUE_SIZE);
        if (next != g_rpm_tail) {
            g_rpm_queue[g_rpm_head] = edge_us;
            g_rpm_head = next;
        } else {
            g_rpm_overflow = true;
        }
    }
    portEXIT_CRITICAL_ISR(&g_input_mux);
}

static void IRAM_ATTR load_ir_isr(void *) {
    uint32_t edge_us = static_cast<uint32_t>(esp_timer_get_time());
    int level = (int)((GPIO.in.val >> LOAD_IR_GPIO) & 1U);
    portENTER_CRITICAL_ISR(&g_input_mux);
    if (g_input_capture) {
        g_isr_load_level = level;
        uint16_t next = (uint16_t)((g_load_head + 1U) % LOAD_ISR_QUEUE_SIZE);
        if (next != g_load_tail) {
            g_load_queue[g_load_head].time_us = edge_us;
            g_load_queue[g_load_head].level = level;
            g_load_head = next;
        } else {
            g_load_overflow = true;
        }
    }
    portEXIT_CRITICAL_ISR(&g_input_mux);
}

static void attach_interrupt(gpio_num_t pin, gpio_isr_t handler, gpio_int_type_t edge) {
    static bool service_ready = false;
    if (!service_ready) {
        const esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3 | ESP_INTR_FLAG_IRAM);
        service_ready = err == ESP_OK || err == ESP_ERR_INVALID_STATE;
    }
    (void)gpio_set_intr_type(pin, edge);
    (void)gpio_isr_handler_add(pin, handler, nullptr);
    (void)gpio_intr_enable(pin);
}

static void detach_interrupt(gpio_num_t pin) {
    (void)gpio_intr_disable(pin);
    (void)gpio_isr_handler_remove(pin);
    (void)gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
}

/* LOAD 未裝載／HOLD 時直接卸除 GPIO3 中斷，減少 ISR 呼叫負擔。 */
static void set_rpm_interrupt(bool enabled) {
    if (enabled && !g_measurement_interrupts_attached) {
        attach_interrupt((gpio_num_t)RPM_IR_GPIO, rpm_ir_isr, RPM_IR_TRIGGER_EDGE);
        g_measurement_interrupts_attached = true;
    } else if (!enabled && g_measurement_interrupts_attached) {
        detach_interrupt((gpio_num_t)RPM_IR_GPIO);
        g_measurement_interrupts_attached = false;
    }
}

/* LOAD 已發射後不再接收 LOAD 中斷；HOLD 完成後才恢復裝載偵測。 */
static void set_load_interrupt(bool enabled) {
    if (enabled && !g_load_interrupt_attached) {
        attach_interrupt((gpio_num_t)LOAD_IR_GPIO, load_ir_isr, LOAD_IR_TRIGGER_EDGE);
        g_load_interrupt_attached = true;
    } else if (!enabled && g_load_interrupt_attached) {
        detach_interrupt((gpio_num_t)LOAD_IR_GPIO);
        g_load_interrupt_attached = false;
    }
}

static void disable_input_capture(void) {
    portENTER_CRITICAL(&g_input_mux);
    g_input_capture = false;
    g_rpm_head = 0U;
    g_rpm_tail = 0U;
    g_load_head = 0U;
    g_load_tail = 0U;
    g_rpm_overflow = false;
    g_load_overflow = false;
    portEXIT_CRITICAL(&g_input_mux);
}

static void restart_input_capture(void) {
    /* 開始、故障重同步及 HOLD 解鎖時，丟棄所有歷史事件。 */
    portENTER_CRITICAL(&g_input_mux);
    g_rpm_head = 0U;
    g_rpm_tail = 0U;
    g_load_head = 0U;
    g_load_tail = 0U;
    g_rpm_overflow = false;
    g_load_overflow = false;
    if (measurement_uses_load()) {
        g_isr_load_level = (int)((GPIO.in.val >> LOAD_IR_GPIO) & 1U);
        g_load_raw = g_isr_load_level;
    } else {
        /* AUTO 模式使用邏輯 READY，不讀 LOAD GPIO。 */
        g_isr_load_level = LOAD_ACTIVE_LEVEL;
        g_load_raw = LOAD_ACTIVE_LEVEL;
        g_load_stable = LOAD_ACTIVE_LEVEL;
    }
    g_load_candidate_us = brd_micros();
    g_input_capture = true;
    portEXIT_CRITICAL(&g_input_mux);
}

static void reset_measurement(bool loaded) {
    g_raw_period_count = 0U;
    g_max_period_us = 0U;
    /* 只重置本次曲線，不清除已發布歷史。 */
    brd_bbp_capture_reset();
    g_period_valid = false;
    g_quiet_expired = true;
    g_has_valid_rpm = false;
    g_current_rpm = 0U;
    g_max_rpm = 0U;
    g_auto_launch_candidate = false;
    g_state = (loaded || !measurement_uses_load()) ? BRD_STATE_LOADED_READY : BRD_STATE_WAIT_LOAD;
    g_show_max = false;
    g_display_max = 0U;
    g_max_lock = false;
    /* 真正開始新量測後，結束上一輪的解除裝載閘門。 */
    g_load_release_required = false;
    g_max_frame_seen = false;
    g_ready_timer_active = false;
    g_display_generation++;
    update_modification_window();
}

/*
    TRIGGER：READY 每滿 TRIGGER_READY_RECHECK_MS 複查去抖後的 LOAD。
    仍裝載就再保持一個週期；已解除則關閉 READY、回 WAIT LOAD 並卸除 RPM ISR。
    在事件批次處理完才檢查，同批已開始轉動就不會被關閉。
*/
static void check_trigger_ready_timeout(void) {
    if (!measurement_is_trigger() || g_state != BRD_STATE_LOADED_READY) {
        g_ready_timer_active = false;
        return;
    }
    if (g_settings_paused) {
        return;
    }
    const uint32_t now_ms = brd_millis();
    if (!g_ready_timer_active) {
        g_ready_timer_active = true;
        g_ready_timer_start_ms = now_ms;
        return;
    }
    if ((uint32_t)(now_ms - g_ready_timer_start_ms) < TRIGGER_READY_RECHECK_MS) {
        return;
    }
    if (g_load_stable == LOAD_ACTIVE_LEVEL) {
        g_ready_timer_start_ms = now_ms;
        return;
    }
    reset_measurement(false);
    set_rpm_interrupt(false);
    /* 轉動後 LOAD ISR 可能已卸除；回 WAIT LOAD 時恢復，下一次裝載立即受理。 */
    set_load_interrupt(true);
}

/*
    只有停止取樣後才執行 BBP 曲線資料轉換。
    曲線從第一個非零週期起，依原始順序取前 32 個有效週期（每圈一點、不重排）；
    超出 BBP 可編碼範圍的週期跳過，由下一個有效週期遞補。
    結束點：收滿 32 點，或轉停（無脈衝歸零），或降到 MAX 結束百分比，以先到者為準；
    不足 32 點時由既有協定補零。
    全程 MAX 獨立寫入 BBP 代表 SP，曲線不必包含全程最高點。
*/
static void publish_stopped_capture(void) {
    if (g_raw_period_count == 0U || g_max_period_us == 0U) {
        return;
    }

    /* 全程 MAX 單獨發送給 Session，不佔用 32 點曲線。 */
    brd_bbp_capture_period(g_max_period_us, g_launch_us, false);

    /* 依原始順序取前 32 個有效週期，絕不均勻抽點或補入後期 MAX。 */
    uint32_t points = 0U;
    for (uint32_t index = 0U; index < g_raw_period_count && points < RPM_BLE_CURVE_POINTS; ++index) {
        if (!brd_bbp::period_valid(g_raw_periods[index])) {
            continue;
        }
        brd_bbp_capture_period(g_raw_periods[index], g_launch_us, true);
        ++points;
    }

    brd_bbp_capture_launch(g_launch_us);
    brd_bbp_capture_finish();
}

static void finish_measurement(void) {
    if (g_state != BRD_STATE_SPINNING_LAUNCHED) {
        return;
    }
    if (!g_has_valid_rpm) {
        /* 沒有有效 RPM 不算發射；TRIGGER 保留啟用。 */
        reset_measurement(measurement_is_trigger());
        return;
    }

    /*
        結束條件成立後，先禁止 ISR 收集 RPM/LOAD，再進入獨立 HOLD。
        HOLD 期間一律不歸零、不接受新 LOAD、不啟動下一輪；BLE 的結果快照
        在進入 HOLD 後才凍結，由主迴圈發送 MAX 與曲線，ISR 不發 BLE。
    */
    disable_input_capture();
    set_rpm_interrupt(false);
    set_load_interrupt(false);
    g_display_max = g_max_rpm;
    g_show_max = true;
    g_display_generation++;
    g_max_lock = true;
    /* TRIGGER 不需先確認解除裝載，HOLD 結束後 LOAD HIGH 去抖即重新 READY。 */
    g_load_release_required = measurement_uses_load() && !measurement_is_trigger();
    g_max_frame_seen = false;
    g_max_lock_start_ms = brd_millis();
    g_state = BRD_STATE_HOLD;
    g_current_rpm = 0U;
    g_period_valid = false;
    g_quiet_expired = true;
    update_modification_window();
    /* ISR 已停收，現在才整理曲線並封存，量測期間不呼叫 BLE Session。 */
    publish_stopped_capture();
}

static void check_launch_threshold(uint32_t event_us, bool quiet_timeout = false) {
    /*
        每一筆即時 RPM 直接比較設定的停止百分比，首筆達標立即結束。
        LOAD 使用 <=；AUTO 使用 <，且須先達 AUTO 最低 RPM 門檻。
        300 ms 無脈衝歸零保護：沒有新的 Falling Edge 也能結束發射。
    */
    (void)quiet_timeout;
    if (g_state != BRD_STATE_SPINNING_LOADED || !g_has_valid_rpm || g_max_rpm == 0U ||
        (!measurement_uses_load() && !g_auto_launch_candidate)) {
        return;
    }
    const uint32_t current_scaled = static_cast<uint32_t>(g_current_rpm) * 100UL;
    const uint32_t finish_scaled = static_cast<uint32_t>(g_max_rpm) *
                                   brd_settings_get().finish_percent;
    const bool reached_finish = measurement_uses_load() ?
        (current_scaled <= finish_scaled) : (current_scaled < finish_scaled);
    if (!reached_finish) {
        return;
    }
    g_launch_us = event_us;
    g_state = BRD_STATE_SPINNING_LAUNCHED;
    increment_counter(g_diagnostics.launch_events);
    finish_measurement();
}

static void process_rpm_edge(uint32_t edge_us) {
    /* LOAD 未裝載時不採樣；AUTO 看到第一次 Falling Edge 後開始。 */
    if (g_state == BRD_STATE_WAIT_LOAD) {
        if (measurement_uses_load()) {
            return;
        }
        g_state = BRD_STATE_LOADED_READY;
    }
    if (g_state == BRD_STATE_LOADED_READY) {
        if (!measurement_uses_load() && g_show_max) {
            reset_measurement(true);
        }
        g_state = BRD_STATE_SPINNING_LOADED;
        /* 開始擷取後 LOAD 腳已無判定功能，立即停止 LOAD ISR。 */
        set_load_interrupt(false);
        update_modification_window();
    }

    if (!g_period_valid) {
        /* 第一次 FALLING 只建立時間基準；第二次起每圈一筆。 */
        g_last_edge_us = edge_us;
        g_last_activity_us = edge_us;
        g_period_valid = true;
        g_quiet_expired = false;
        return;
    }

    /* 32-bit 無號相減，自動支援 brd_micros() 約 71 分鐘回繞。 */
    const uint32_t period_us = static_cast<uint32_t>(edge_us - g_last_edge_us);
    g_last_edge_us = edge_us;
    g_last_activity_us = edge_us;
    g_quiet_expired = false;
    if (period_us == 0U) {
        /* [必要邊界] 避免除以零，非零期間一律不濾波。 */
        return;
    }

    /* 首先原樣保存整圈時間，不進行排序／中位數／抽點。 */
    const bool period_recorded = g_raw_period_count < RPM_RAW_CAPTURE_CAPACITY;
    if (period_recorded) {
        g_raw_periods[g_raw_period_count++] = period_us;
    } else {
        increment_counter(g_diagnostics.raw_capture_overflows);
    }
    increment_counter(g_diagnostics.raw_periods_seen);

    /* 60 秒/週期/每圈脈衝數；協定僅能顯示 0..60000 RPM。 */
    const uint32_t rpm = (60000000UL / period_us) / PULSES_PER_REV;
    g_current_rpm = static_cast<uint16_t>(rpm > RPM_VALID_MAX ? RPM_VALID_MAX : rpm);
    if (g_current_rpm != 0U) {
        g_has_valid_rpm = true;
    }
    if (g_current_rpm > g_max_rpm) {
        g_max_rpm = g_current_rpm;
        /* 即便全量 RAM 滿，也保留 MAX 對應的未處理原始週期。 */
        g_max_period_us = rpm > RPM_VALID_MAX ? (60000000UL / RPM_VALID_MAX) : period_us;
    }
    if (!measurement_uses_load() && !g_auto_launch_candidate &&
        g_current_rpm >= brd_settings_get().auto_min_rpm) {
        g_auto_launch_candidate = true;
    }
    check_launch_threshold(edge_us);
}

// confirmed_us 是 LOAD 電位維持 cfg 去抖時間（預設 50 ms）後的確認時間。
static void handle_load_change(uint32_t confirmed_us) {
    (void)confirmed_us;
    if (!measurement_uses_load()) {
        return;
    }

    g_load_stable = g_load_raw;
    increment_counter(g_diagnostics.load_stable_transitions);
    /*
        HOLD 後尚未確認真正解除裝載時，
        即使 GPIO1 已經維持 HIGH 50ms，也不准重置 MAX 或重新開始 RPM。
        LOW 的獨立解除裝載計時由 INPUT_TIMER_LOAD_RELEASE 處理。
    */
    if (g_load_release_required) {
        return;
    }

    /*
        RPM 已開始後，LOAD 只更新穩定顯示狀態，不得再重置量測。
        LOAD HIGH / LOW 都不參與發射成功，也不能清除 RPM / MAX / 曲線。
    */
    if (g_state == BRD_STATE_SPINNING_LOADED ||
        g_state == BRD_STATE_SPINNING_LAUNCHED) {
        return;
    }

    if (g_load_stable == LOAD_ACTIVE_LEVEL) {
        /*
            只有 WAIT_LOAD -> LOAD 穩定 HIGH cfg 去抖時間 才能啟動新一輪量測。
            已經 READY 或 SPINNING 時再次 HIGH 不得重置正在進行的資料。
        */
        if (g_state == BRD_STATE_WAIT_LOAD) {
            reset_measurement(true);
            /* 只有裝載去抖成立才啟用 GPIO3 FALLING ISR。 */
            set_rpm_interrupt(true);
        }
        return;
    }

    if (g_state == BRD_STATE_LOADED_READY && !measurement_is_trigger()) {
        /* 尚未出現 RPM 就取消裝載時，回 WAIT_LOAD 並維持歸零。
           TRIGGER 已啟用的 1 次採樣不因解除裝載而取消。 */
        reset_measurement(false);
        set_rpm_interrupt(false);
    }
}

enum input_timer_t {
    INPUT_TIMER_NONE,
    INPUT_TIMER_LOAD,
    /* 即使舊 g_load_stable 恰好是 LOW，也驗證實體 LOW 持續去抖時間。 */
    INPUT_TIMER_LOAD_RELEASE,
    INPUT_TIMER_ZERO,
    INPUT_TIMER_IDLE,
    INPUT_TIMER_EMPTY_LAUNCH,
    INPUT_TIMER_AUTO_RESET
};

static void consider_timer(uint32_t deadline, input_timer_t type, uint32_t until_us,
                           bool include_equal, input_timer_t &selected, uint32_t &selected_us) {
    bool due = time_before(deadline, until_us) || (include_equal && deadline == until_us);
    if (due && (selected == INPUT_TIMER_NONE || time_before(deadline, selected_us))) {
        selected = type;
        selected_us = deadline;
    }
}

static void advance_input_time(uint32_t until_us, bool include_equal_timeouts,
                               bool suppress_rpm_timeouts) {
    /*
        事件時間排序、micros 回繞與溢位期間的 timeout 暫停。
        已達有效門檻的 AUTO 與 LOAD 共用無脈衝歸零備援。
        AUTO 未達門檻時，250ms 無有效 RPM 重置，不發布 MAX。
    */
    for (uint8_t pass = 0U; pass < 6U && !g_max_lock; pass++) {
        input_timer_t timer = INPUT_TIMER_NONE;
        uint32_t deadline = 0UL;
        if (measurement_uses_load()) {
            if (g_load_raw != g_load_stable) {
                consider_timer(static_cast<uint32_t>(g_load_candidate_us + LOAD_IR_DEBOUNCE_US),
                               INPUT_TIMER_LOAD, until_us, true, timer, deadline);
            }
            /*
                HOLD 到期後才重新開始觀察 GPIO1。
                LOW 必須真實維持完整 LOAD_IR_DEBOUNCE_US，不能靠程式指定 LOW。
                即使原穩定狀態原本就是 LOW，也能完成這次實體釋放確認。
            */
            if (g_load_release_required && g_load_raw != LOAD_ACTIVE_LEVEL) {
                consider_timer(static_cast<uint32_t>(g_load_candidate_us + LOAD_IR_DEBOUNCE_US),
                               INPUT_TIMER_LOAD_RELEASE, until_us, true, timer, deadline);
            }
            if (!suppress_rpm_timeouts) {
                bool spinning = g_state == BRD_STATE_SPINNING_LOADED ||
                                g_state == BRD_STATE_SPINNING_LAUNCHED;
                if (spinning && !g_quiet_expired) {
                    consider_timer(static_cast<uint32_t>(g_last_activity_us + RPM_ZERO_TIMEOUT_MS * 1000UL),
                                   INPUT_TIMER_ZERO, until_us, include_equal_timeouts, timer, deadline);
                }
                if (g_state == BRD_STATE_SPINNING_LOADED && !g_has_valid_rpm) {
                    consider_timer(static_cast<uint32_t>(g_last_activity_us + PRELAUNCH_IDLE_RESET_MS * 1000UL),
                                   INPUT_TIMER_IDLE, until_us, include_equal_timeouts, timer, deadline);
                }
                if (g_state == BRD_STATE_SPINNING_LAUNCHED && !g_has_valid_rpm) {
                    consider_timer(static_cast<uint32_t>(g_launch_us + POST_LAUNCH_NO_RPM_TIMEOUT_MS * 1000UL),
                                   INPUT_TIMER_EMPTY_LAUNCH, until_us, include_equal_timeouts, timer, deadline);
                }
            }
        } else if (!suppress_rpm_timeouts && g_state == BRD_STATE_SPINNING_LOADED) {
            if (!g_quiet_expired && g_has_valid_rpm) {
                uint32_t zero_ms = g_auto_launch_candidate ? RPM_ZERO_TIMEOUT_MS : AUTO_RESET_ZERO_MS;
                input_timer_t zero_type = g_auto_launch_candidate ? INPUT_TIMER_ZERO : INPUT_TIMER_AUTO_RESET;
                consider_timer(static_cast<uint32_t>(g_last_activity_us + zero_ms * 1000UL),
                               zero_type, until_us, include_equal_timeouts, timer, deadline);
            }
            if (!g_has_valid_rpm) {
                consider_timer(static_cast<uint32_t>(g_last_activity_us + PRELAUNCH_IDLE_RESET_MS * 1000UL),
                               INPUT_TIMER_IDLE, until_us, include_equal_timeouts, timer, deadline);
            }
        }
        if (timer == INPUT_TIMER_NONE) { return; }
        if (timer == INPUT_TIMER_LOAD) {
            handle_load_change(deadline);
        } else if (timer == INPUT_TIMER_LOAD_RELEASE) {
            /* 解除裝載已通過真實 LOW 去抖；等待下一次 HIGH。 */
            g_load_stable = g_load_raw;
            g_load_release_required = false;
        } else if (timer == INPUT_TIMER_ZERO) {
            g_current_rpm = 0U;
            g_period_valid = false;
            g_quiet_expired = true;
            check_launch_threshold(deadline, true);
        } else if (timer == INPUT_TIMER_IDLE) {
            /* TRIGGER 的啟用與裝載狀態無關，閒置歸零後仍維持 READY。 */
            reset_measurement(!measurement_uses_load() || measurement_is_trigger() ||
                              g_load_stable == LOAD_ACTIVE_LEVEL);
        } else if (timer == INPUT_TIMER_EMPTY_LAUNCH) {
            finish_measurement();
        } else if (timer == INPUT_TIMER_AUTO_RESET) {
            reset_measurement(true);
        }
    }
}

static void snapshot_inputs(uint16_t &rpm_count, uint16_t &load_count, uint32_t &now_us,
                            bool &rpm_overflow, bool &load_overflow) {
    rpm_count = 0U;
    load_count = 0U;
    portENTER_CRITICAL(&g_input_mux);
    rpm_overflow = g_rpm_overflow;
    load_overflow = measurement_uses_load() ? g_load_overflow : false;
    g_rpm_overflow = false;
    g_load_overflow = false;
    while (g_rpm_tail != g_rpm_head && rpm_count < RPM_ISR_QUEUE_SIZE) {
        g_rpm_batch[rpm_count] = g_rpm_queue[g_rpm_tail];
        rpm_count++;
        g_rpm_tail = (uint16_t)((g_rpm_tail + 1U) % RPM_ISR_QUEUE_SIZE);
    }
    if (measurement_uses_load()) {
        while (g_load_tail != g_load_head && load_count < LOAD_ISR_QUEUE_SIZE - 1U) {
            g_load_batch[load_count].time_us = g_load_queue[g_load_tail].time_us;
            g_load_batch[load_count].level = g_load_queue[g_load_tail].level;
            load_count++;
            g_load_tail = (uint16_t)((g_load_tail + 1U) % LOAD_ISR_QUEUE_SIZE);
        }
    } else {
        /* AUTO 不累積、不處理 LOAD 事件。 */
        g_load_tail = g_load_head;
    }
    now_us = brd_micros();
    if (measurement_uses_load()) {
        int actual_level = (int)((GPIO.in.val >> LOAD_IR_GPIO) & 1U);
        if (actual_level != g_isr_load_level && !load_overflow) {
            /* 補捉尚未送達的 ISR；補捉時間起重新完整去抖。 */
            g_load_batch[load_count].time_us = now_us;
            g_load_batch[load_count].level = actual_level;
            load_count++;
            g_isr_load_level = actual_level;
        }
    }
    portEXIT_CRITICAL(&g_input_mux);
}

void brd_measurement_begin(void) {
    /* 允許主 loop 重複呼叫；ADC 故障恢復時才重新建立量測。 */
    if (g_measurement_enabled) {
        return;
    }
    g_measurement_stopped = false;
    reset_measurement(!measurement_uses_load());
    g_load_stable = measurement_uses_load() ? LOW : LOAD_ACTIVE_LEVEL;
    restart_input_capture();
    g_measurement_enabled = true;
    set_rpm_interrupt(!measurement_uses_load());
    set_load_interrupt(measurement_uses_load());
    update_modification_window();
}

void brd_measurement_stop(void) {
    if (g_measurement_stopped) {
        return;
    }
    g_measurement_stopped = true;
    g_measurement_enabled = false;
    disable_input_capture();
    set_rpm_interrupt(false);
    set_load_interrupt(false);
    reset_measurement(!measurement_uses_load());
    g_load_raw = measurement_uses_load() ? LOW : LOAD_ACTIVE_LEVEL;
    g_load_stable = measurement_uses_load() ? LOW : LOAD_ACTIVE_LEVEL;
    /* 低電/ADC 故障中斷的一發不發布。 */
    brd_bbp_capture_abort();
}

void brd_measurement_update(void) {
    if (!g_measurement_enabled) {
        return;
    }
    if (g_max_lock) {
        /* 三種模式共用 SAVE 成功後生效的 HOLD 時間。 */
        const uint32_t hold_interval_ms = brd_settings_get().hold_ms;
        if ((uint32_t)(brd_millis() - g_max_lock_start_ms) < hold_interval_ms) {
            return;
        }
        /*
            HOLD 結束：LOAD 在 2.5 秒後正式回 WAIT LOAD。
            不清除 MAX、不偽造 LOAD LOW，也不因原腳位維持 HIGH 而進 LOADED。
            下一輪必須觀察 LOW 穩定 50ms，再收到 HIGH 穩定 50ms。
        */
        g_max_lock = false;
        g_state = BRD_STATE_WAIT_LOAD;
        if (measurement_is_trigger()) {
            /*
                TRIGGER：HOLD 期間的 LOAD 一律忽略，HOLD 結束後不要求先解除裝載。
                穩定狀態視為未裝載，restart_input_capture() 讀回實體電位；
                若仍為 HIGH，完整去抖確認後立即歸零並重新 READY。
            */
            g_load_release_required = false;
            g_load_stable = !LOAD_ACTIVE_LEVEL;
        } else if (measurement_uses_load()) {
            g_load_release_required = true;
        } else {
            /* AUTO HOLD 結束後回邏輯 READY；MAX 保留到下一次 RPM 啟動。 */
            g_state = BRD_STATE_LOADED_READY;
            g_current_rpm = 0U;
            g_has_valid_rpm = false;
            g_period_valid = false;
            g_quiet_expired = true;
            g_auto_launch_candidate = false;
        }
        update_modification_window();
        restart_input_capture();
        set_rpm_interrupt(!measurement_uses_load());
        set_load_interrupt(measurement_uses_load());
        return;
    }

    uint16_t rpm_count;
    uint16_t load_count;
    uint32_t now_us;
    bool rpm_overflow;
    bool load_overflow;
    snapshot_inputs(rpm_count, load_count, now_us, rpm_overflow, load_overflow);
    if (rpm_overflow) {
        /*
            RPM Queue overflow 不 abort 整次 Capture。
            snapshot 內已保存的事件仍依序處理，保留已取得的原始週期與 MAX。
            缺失區段在批次處理完成後只重新建立 Falling 週期基準，避免把 Queue overflow
            誤判成 300 ms 無脈衝而提前完成發射。
        */
        increment_counter(g_diagnostics.rpm_queue_overflows);
    }
    if (measurement_uses_load() && load_overflow) {
        /*
            LOAD Queue overflow 不得中止 RPM 採樣。
            LOAD 在 SPINNING 階段不參與發射判定；即使 LOAD 邊沿遺失，也只丟棄
            本批 LOAD 歷史並從目前實體電位重新做 cfg 去抖時間。
        */
        increment_counter(g_diagnostics.load_queue_overflows);
        load_count = 0U;
        portENTER_CRITICAL(&g_input_mux);
        g_isr_load_level = (int)((GPIO.in.val >> LOAD_IR_GPIO) & 1U);
        g_load_raw = g_isr_load_level;
        g_load_candidate_us = now_us;
        g_load_head = 0U;
        g_load_tail = 0U;
        g_load_overflow = false;
        portEXIT_CRITICAL(&g_input_mux);
    }

    uint16_t rpm_index = 0U;
    uint16_t load_index = 0U;
    while ((rpm_index < rpm_count || load_index < load_count) && !g_max_lock) {
        bool use_rpm = rpm_index < rpm_count &&
            (load_index >= load_count ||
             !time_before(g_load_batch[load_index].time_us, g_rpm_batch[rpm_index]));
        uint32_t event_us = use_rpm ? g_rpm_batch[rpm_index] : g_load_batch[load_index].time_us;
        advance_input_time(event_us, false, rpm_overflow);
        if (g_max_lock) {
            break;
        }
        if (use_rpm) {
            process_rpm_edge(g_rpm_batch[rpm_index++]);
        } else {
            const input_edge_t &edge = g_load_batch[load_index++];
            if (measurement_uses_load()) {
                g_load_raw = edge.level;
                g_load_candidate_us = edge.time_us;
            }
        }
    }
    if (!g_max_lock && rpm_overflow) {
        /*
            Queue overflow 代表部分 Falling Edge 可能遺失；中斷前後跨缺口
            不可當作一圈計算，只清除週期基準重新同步。
            同時把 quiet timeout 起點移到本次重新同步時間，避免立即觸發 300 ms 歸零。
        */
        g_period_valid = false;
        if (g_state == BRD_STATE_SPINNING_LOADED && g_has_valid_rpm) {
            g_last_activity_us = now_us;
            g_quiet_expired = false;
        }
    }
    if (!g_max_lock) {
        advance_input_time(now_us, true, false);
        check_trigger_ready_timeout();
    }
    update_modification_window();
}

brd_display_t brd_measurement_get_display(void) {
    brd_display_t display;
    /* AUTO 的 BLE 裝載旗標直接跟隨即時 RPM；OLED 文字另由 AUTO READY 固定顯示。 */
    /*
        LOAD 顯示以有效量測狀態為準，不能讓 HOLD 結束時
        GPIO1 尚 HIGH 就誤顯示 LOADED READY。進行中的量測以去抖後的
        LOAD 狀態作為 BLE bit2；下一輪必須真實 LOW->HIGH 去抖。
    */
    /* TRIGGER：已啟用 1 次採樣即為 READY，不論 LOAD 是否仍在。 */
    const bool armed = g_state != BRD_STATE_WAIT_LOAD && g_state != BRD_STATE_HOLD;
    display.loaded = measurement_is_trigger() ? armed :
                     measurement_uses_load() ?
                     (armed && g_load_stable == LOAD_ACTIVE_LEVEL) :
                     (g_current_rpm != 0U);
    display.show_max = g_show_max;
    display.value = g_show_max ? g_display_max : g_current_rpm;
    display.generation = g_display_generation;
    display.hold_active = g_show_max && g_max_lock;
    return display;
}

brd_measurement_diagnostics_t brd_measurement_get_diagnostics(void) {
    return g_diagnostics;
}

void brd_measurement_max_frame_presented(uint32_t generation) {
    if (!g_measurement_enabled || !g_show_max ||
        generation != g_display_generation || g_max_frame_seen) {
        return;
    }
    /* 只有目前仍在 HOLD 才接受 OLED 回報；過期幀不能再鎖住量測。 */
    if (g_state != BRD_STATE_HOLD || !g_max_lock) {
        return;
    }
    g_max_frame_seen = true;
    g_max_lock_start_ms = brd_millis();
    disable_input_capture();
}

/*
    LOAD 維持 WAIT_LOAD；AUTO 的 READY 亦屬非量測安全時段。
    TRIGGER 的 READY 可在解除裝載後長時間維持，同樣視為安全時段。
*/
bool brd_measurement_storage_allowed(void) {
    return !g_measurement_enabled || g_state == BRD_STATE_WAIT_LOAD ||
           ((!measurement_uses_load() || measurement_is_trigger()) &&
            g_state == BRD_STATE_LOADED_READY);
}

/* callback 與主 loop 共用安全窗口；已排入 GPIO 事件時先處理量測。 */
bool brd_measurement_modifications_allowed(void) {
    portENTER_CRITICAL(&g_input_mux);
    bool allowed = g_modification_window && !g_rpm_overflow && !g_load_overflow &&
                   g_rpm_head == g_rpm_tail && g_load_head == g_load_tail && !g_settings_paused;
    portEXIT_CRITICAL(&g_input_mux);
    return allowed;
}
bool brd_measurement_pause_for_settings(void) {
    portENTER_CRITICAL(&g_input_mux);
    bool allowed = g_modification_window && !g_rpm_overflow && !g_load_overflow &&
                   g_rpm_head == g_rpm_tail && g_load_head == g_load_tail && !g_settings_paused;
    if (allowed) {
        g_settings_paused = true;
        g_input_capture = false;
    }
    portEXIT_CRITICAL(&g_input_mux);
    return allowed;
}
void brd_measurement_resume_after_settings(bool applied) {
    if (!g_settings_paused) { return; }
    if (applied && g_measurement_enabled) {
        /* 設定切換後重新同步 RPM/LOAD 中斷啟用條件。 */
        set_load_interrupt(measurement_uses_load());
        g_period_valid = false;
        g_quiet_expired = true;
        g_has_valid_rpm = false;
        g_current_rpm = g_max_rpm = 0U;
        g_auto_launch_candidate = false;
        g_load_stable = measurement_uses_load() ? LOW : LOAD_ACTIVE_LEVEL;
        if (measurement_is_trigger()) {
            /* TRIGGER 沒有解除裝載閘門；切換自 LOAD 時不得沿用。 */
            g_load_release_required = false;
        }
        g_state = !measurement_uses_load() && !g_max_lock ?
                  BRD_STATE_LOADED_READY : BRD_STATE_WAIT_LOAD;
        g_ready_timer_active = false;
    }
    portENTER_CRITICAL(&g_input_mux);
    g_settings_paused = false;
    portEXIT_CRITICAL(&g_input_mux);
    update_modification_window();
    if (g_measurement_enabled && !g_max_lock) {
        restart_input_capture();
        set_rpm_interrupt(!measurement_uses_load() || g_state == BRD_STATE_LOADED_READY);
    }
}

/*
    READY 與轉動採樣期間需要固定 80 MHz：RPM ISR 已啟用，
    不可承受閒置降頻後中斷進入時的升頻延遲。WAIT LOAD / HOLD / 停止時可降頻。
*/
bool brd_measurement_full_speed_required(void) {
    return g_measurement_enabled &&
           (g_state == BRD_STATE_LOADED_READY ||
            g_state == BRD_STATE_SPINNING_LOADED ||
            g_state == BRD_STATE_SPINNING_LAUNCHED);
}

/* 主 loop 以此禁止量測期間執行 Notify/歷史寫入/OTA 排程。 */
bool brd_measurement_capture_active(void) {
    return g_measurement_enabled &&
           (g_state == BRD_STATE_SPINNING_LOADED || g_state == BRD_STATE_SPINNING_LAUNCHED);
}
