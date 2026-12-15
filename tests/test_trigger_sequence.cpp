/*
    使用真實 TRIGGER 量測 + BBP Session 驗證：
    LOAD HIGH 去抖後歸零並 READY；解除裝載仍維持 READY；
    MAX <= 1000 RPM 不算發射、保留啟用；MAX > 1000 才發布並進 HOLD；
    HOLD 期間忽略 LOAD；HOLD 結束後 LOAD 仍 HIGH 去抖即重新 READY，不需先解除裝載。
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
    assert(!ready());
    rpm(100U); rpm(6000U); /* 尚未觸發：不採樣。 */
    assert(!brd_measurement_get_display().show_max && brd_measurement_get_display().value == 0U);

    /* 1. 裝載去抖後 READY。 */
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US - 1U);
    assert(!ready());
    tick(1U);
    assert(ready());

    /* 2. 解除裝載不取消已啟用的採樣。 */
    load(LOW, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());

    /* 3. MAX 800 與恰好 1000 RPM 都不算發射：不發布、維持 READY 並歸零。 */
    spin_then_stop(75000U);
    assert(ready() && finish_calls == 0U);
    assert(!brd_measurement_get_display().show_max && brd_measurement_get_display().value == 0U);
    spin_then_stop(60000U);
    assert(ready() && finish_calls == 0U);
    assert(brd_measurement_get_diagnostics().launch_events == 0U);

    /* 4. 閒置超過 PRELAUNCH 時間（單一邊沿）也不取消啟用。 */
    rpm(100U);
    tick(PRELAUNCH_IDLE_RESET_MS * 1000UL + 1000UL);
    assert(ready());

    /* 5. LOAD 已解除仍可發射；超過 1000 RPM 才發布並進 HOLD。 */
    shot_10000_then_3000();
    assert(finish_calls == 1U && !ready());
    /* HOLD 期間 LOAD 彈跳與 RPM 均忽略。 */
    load(HIGH, 10000U);
    load(LOW, 10000U);
    load(HIGH, 10000U);
    rpm(5000U); rpm(6000U); rpm(20000U);
    finish_hold();
    assert(session.state().total == 1U && session.state().lifetime_max == 10000U);

    /* 6. HOLD 結束時 LOAD 仍 HIGH：不需先解除裝載，去抖確認後立即 READY 並歸零。 */
    assert(!ready());
    assert(brd_measurement_get_display().show_max);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    assert(!brd_measurement_get_display().show_max && brd_measurement_get_display().value == 0U);

    shot_10000_then_3000();
    assert(finish_calls == 2U);
    finish_hold();
    assert(session.state().total == 2U);

    /* 7. HOLD 期間取下：HOLD 結束後 WAIT LOAD 保留 MAX，RPM 不採樣，再裝載才 READY。 */
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready());
    shot_10000_then_3000();
    assert(finish_calls == 3U);
    load(LOW, 10000U);
    finish_hold();
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(!ready() && brd_measurement_get_display().show_max);
    rpm(100U); rpm(6000U); rpm(20000U);
    assert(finish_calls == 3U && brd_measurement_get_display().value == 10000U);
    load(HIGH, 1000U);
    tick(LOAD_IR_DEBOUNCE_US + 1000U);
    assert(ready() && !brd_measurement_get_display().show_max);
    assert(brd_measurement_storage_allowed());

    puts("PASS: TRIGGER -> READY latch -> >1000 RPM launch -> HOLD -> immediate READY on LOAD.");
}
