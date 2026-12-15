/* 充電 DET 使用內部上拉，其餘輸入腳不啟用內部上下拉。 */
#include <driver/gpio.h>

#include "brd_config.h"
#include "brd_io.h"

static void configure_pin(uint8_t pin, gpio_mode_t mode, bool pull_up) {
    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << pin;
    config.mode = mode;
    config.pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    (void)gpio_config(&config);
}

static void input_without_pull(uint8_t pin) {
    configure_pin(pin, GPIO_MODE_INPUT, false);
}

void brd_io_begin(void) {
    input_without_pull(RPM_IR_GPIO);
    input_without_pull(LOAD_IR_GPIO);

    /* GPIO0 作電池 ADC；初始化時不啟用內部上下拉。 */
    input_without_pull(BATTERY_ADC_GPIO);

    /* GPIO10 使用內部上拉，關閉內部下拉。 */
    configure_pin(CHRG_DET_GPIO, GPIO_MODE_INPUT, true);

    /* I2C 啟動前先清除 SDA/SCL 可能殘留的內部上下拉。 */
    input_without_pull(I2C_SDA_GPIO);
    input_without_pull(I2C_SCL_GPIO);

    /* 先設定輸出鎖存電位，再切換為 OUTPUT，固定關閉 LED。 */
    (void)gpio_set_level((gpio_num_t)STATUS_LED_GPIO, STATUS_LED_INACTIVE_LEVEL);
    configure_pin(STATUS_LED_GPIO, GPIO_MODE_OUTPUT, false);
    (void)gpio_set_level((gpio_num_t)STATUS_LED_GPIO, STATUS_LED_INACTIVE_LEVEL);
}

bool brd_io_is_charging(void) {
    /* 僅讀取 DET 電位，不更動上拉模式或 LED 狀態。 */
    return gpio_get_level((gpio_num_t)CHRG_DET_GPIO) == CHRG_ACTIVE_LEVEL;
}

/* IR TEST 只讀取兩組量測 GPIO，不重新初始化或搶占 RPM / LOAD ISR。 */
bool brd_io_read_ir1(void) {
    return gpio_get_level((gpio_num_t)RPM_IR_GPIO) == IR_TEST_TRIGGER_LEVEL;
}

bool brd_io_read_ir2(void) {
    return gpio_get_level((gpio_num_t)LOAD_IR_GPIO) == IR_TEST_TRIGGER_LEVEL;
}
