/*
    使用真實 TRIGGER 量測 + BBP Session 驗證：
    LOAD HIGH 去抖後歸零並 READY；解除裝載仍維持 READY；
    無最低轉速門檻：任何有效轉動（800 RPM 亦同）轉停或降到 30% 即發布並進 HOLD；
    HOLD 期間忽略 LOAD；HOLD 結束後 LOAD 仍 HIGH 去抖即重新 READY，不需先解除裝載。
    READY 每 30 秒複查 LOAD：仍裝載續留，已解除則關閉；重新 READY 重新計時。
    READY / 轉動需要固定 80 MHz，WAIT LOAD / HOLD 不需要。
*/
#include <cassert>
#include <cstdio>
#include "test_host.h"
#include <soc/gpio_struct.h>
#include "brd_config.h"
#include "brd_measurement.h"
#include "brd_settings.h"
#include "brd_bbp_session.h"

uint64_t test_clock_us = 100000ULL;
void (*test_interrupts[32])(void *) = {};
TestGPIO GPIO = {};
static brd_bbp::Session session;
static unsigned finish_calls = 0U;

const brd_settings::Values &brd_settings_get() {
    static const brd_settings::Values value = {BRD_MEASUREMENT_MODE_TRIGGER, 0U, 30U, 2000U,
                                               BATTERY_CAPACITY_200_MAH, OLED_MAX_HOLD_MS};
    return value;
}
void brd_bbp_capture_reset() { session.reset_capture(); }
void brd_bbp_capture_period(uint32_t period, uint32_t time, bool record) {
    session.period(period, time, record);
}
void brd_bbp_capture_launch(uint32_t time) { session.launched(time); }
void brd_bbp_capture_finish() {
    assert(brd_measurement_get_display().hold_active);
    ++finish_calls;
    session.finish();
}
void brd_bbp_capture_abort() { session.abort(); }

static void tick(uint32_t us) {
    test_clock_us += us;
    brd_measurement_update();
}
static void load(int level, uint32_t us) {
    test_clock_us += us;
    GPIO.in.val = (GPIO.in.val & ~(1U << LOAD_IR_GPIO)) |
                  (static_cast<uint32_t>(level) << LOAD_IR_GPIO);
    if (test_interrupts[LOAD_IR_GPIO]) { test_interrupts[LOAD_IR_GPIO](nullptr); }
    brd_measurement_update();
}
static void rpm(uint32_t us) {
    test_clock_us += us;
    if (test_interrupts[RPM_IR_GPIO]) { test_interrupts[RPM_IR_GPIO](nullptr); }
    brd_measurement_update();
}
static bool ready() { return brd_measurement_get_display().loaded; }
static bool full_speed() { return brd_measurement_full_speed_required(); }
static const uint32_t RECHECK_US = TRIGGER_READY_RECHECK_MS * 1000UL;

/* 固定週期轉動數圈後停止，交由 300 ms 無脈衝歸零結束本段。 */
static void spin_then_stop(uint32_t period_us) {
    rpm(100U);
    for (unsigned i = 0U; i < 4U; ++i) { rpm(period_us); }
    tick(RPM_ZERO_TIMEOUT_MS * 1000UL + 1000UL);
}
static void shot_10000_then_3000() {
    rpm(100U);
    for (unsigned i = 0U; i < 5U; ++i) { rpm(6000U); }
    assert(!brd_measurement_get_display().show_max);
    rpm(20000U); /* 3000 == MAX*30%，與 LOAD 相同以 <= 結束。 */
    assert(brd_measurement_get_display().hold_active);
    assert(brd_measurement_get_display().show_max);
    assert(brd_measurement_get_display().value == 10000U);
}
static void finish_hold() {
    brd_measurement_max_frame_presented(brd_measurement_get_display().generation);
    tick(600000U);
    session.update(test_micros(), BBP_PUBLISH_MIN_DELAY_US);
    tick(OLED_MAX_HOLD_MS * 1000UL - 600000UL - 1000UL);
    assert(brd_measurement_get_display().hold_active);
    tick(2000U);
    assert(!brd_measurement_get_display().hold_active);
}

int main() {
    brd_measurement_begin();
    assert(!ready() && !full_speed());
    rpm(100U); rpm(6000U); /* 尚未觸發：不採樣。 */
    assert(!brd_measurement_get_display().show_max && brd_measurement_get_display().value == 0U);

    /* 1. 裝載去抖後 READY。 */
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US - 1U);
    assert(!ready());
    tick(1U);
    assert(ready() && full_speed());

    /* 2. 解除裝載不取消已啟用的採樣。 */
    load(LOW, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());

    /* 3. 無最低轉速門檻：800 RPM 轉停也發布，曲線從第一個非零週期記到轉停為止。 */
    spin_then_stop(75000U);
    assert(finish_calls == 1U && brd_measurement_get_display().hold_active);
    assert(brd_measurement_get_display().value == 800U);
    finish_hold();
    assert(session.state().total == 1U && session.state().lifetime_max == 800U);
    for (unsigned i = 0U; i < 4U; ++i) { assert(session.state().curve[i] == 9375U); }
    assert(session.state().curve[4] == 0U);
    /* LOAD 已解除：HOLD 後回 WAIT LOAD，重新裝載後再解除，READY 仍保留。 */
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(!ready());
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    load(LOW, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());

    /* 4. 閒置超過 PRELAUNCH 時間（單一邊沿）也不取消啟用。 */
    rpm(100U);
    tick(PRELAUNCH_IDLE_RESET_MS * 1000UL + 1000UL);
    assert(ready());

    /* 5. LOAD 已解除仍可發射，降到 30% 即發布並進 HOLD。 */
    shot_10000_then_3000();
    assert(finish_calls == 2U && !ready() && !full_speed());
    /* HOLD 期間 LOAD 彈跳與 RPM 均忽略。 */
    load(HIGH, 10000U);
    load(LOW, 10000U);
    load(HIGH, 10000U);
    rpm(5000U); rpm(6000U); rpm(20000U);
    finish_hold();
    assert(session.state().total == 2U && session.state().lifetime_max == 10000U);

    /* 6. HOLD 結束時 LOAD 仍 HIGH：不需先解除裝載，去抖確認後立即 READY 並歸零。 */
    assert(!ready());
    assert(brd_measurement_get_display().show_max);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    assert(!brd_measurement_get_display().show_max && brd_measurement_get_display().value == 0U);

    shot_10000_then_3000();
    assert(finish_calls == 3U);
    finish_hold();
    assert(session.state().total == 3U);

    /* 7. HOLD 期間取下：HOLD 結束後 WAIT LOAD 保留 MAX，RPM 不採樣，再裝載才 READY。 */
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    shot_10000_then_3000();
    assert(finish_calls == 4U);
    load(LOW, 10000U);
    finish_hold();
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(!ready() && brd_measurement_get_display().show_max);
    rpm(100U); rpm(6000U); rpm(20000U);
    assert(finish_calls == 4U && brd_measurement_get_display().value == 10000U);
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready() && !brd_measurement_get_display().show_max);
    assert(brd_measurement_storage_allowed());

    /* 8. READY 滿 30 秒仍裝載：繼續保持，並重新計時下一個 30 秒。 */
    tick(RECHECK_US + 1000U);
    assert(ready() && full_speed());

    /* 9. 解除裝載後 READY 先保留，到下一次複查才關閉。 */
    load(LOW, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    tick(RECHECK_US - 200000U);
    assert(ready());
    tick(200000U);
    assert(!ready() && !full_speed());
    rpm(100U); rpm(6000U); rpm(6000U); /* 已關閉：RPM 不採樣。 */
    assert(brd_measurement_get_display().value == 0U && finish_calls == 4U);

    /* 10. 關閉後可再裝載；閒置歸零重新 READY 時重新計時。 */
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    load(LOW, 1000U);
    tick(20000000U);
    assert(ready());
    rpm(100U);              /* 單一邊沿沒有轉速：閒置歸零後重新 READY。 */
    tick(PRELAUNCH_IDLE_RESET_MS * 1000UL + 1000UL);
    assert(ready() && finish_calls == 4U);
    tick(20000000U);        /* 自首次 READY 已逾 40 秒，但自歸零只 20 秒。 */
    assert(ready());
    tick(RECHECK_US - 20000000U + 1000U);
    assert(!ready() && !full_speed());

    /* 11. 轉動中不受複查影響：超過 30 秒仍在轉也照常完成發射。 */
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    load(LOW, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    tick(RECHECK_US - 1000000U);
    assert(ready());
    rpm(100U);
    for (unsigned i = 0U; i < 400U; ++i) { rpm(6000U); } /* 轉動跨過 30 秒複查點。 */
    assert(full_speed() && !brd_measurement_get_display().show_max);
    rpm(20000U);
    assert(brd_measurement_get_display().hold_active && finish_calls == 5U);

    puts("PASS: TRIGGER -> READY latch -> any RPM launch -> HOLD -> immediate READY on LOAD"
         " -> 30 s READY recheck.");
}
