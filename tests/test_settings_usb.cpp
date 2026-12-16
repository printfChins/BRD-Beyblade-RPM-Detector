/* USB 設定通道：請求行解析、識別與讀值、保存停用藍牙，以及與 BLE 草稿的互斥。 */
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <driver/usb_serial_jtag.h>
#include "brd_config.h"
#include "brd_settings.h"
#include "brd_settings_usb.h"
#include "brd_settings_usb_protocol.h"

uint64_t test_clock_us = 1000000U;
std::map<std::string, std::vector<uint8_t>> test_nvs;
unsigned test_flash_writes = 0U;
bool test_flash_fail = false;
static bool g_battery_ok = true;
static bool g_measurement_ok = true;
static bool g_ota_busy = false;
static bool g_charging = false;
/* false 時設定模組延後寫入 Flash。 */
static bool g_pause_ok = true;
bool brd_battery_measurement_allowed() { return g_battery_ok; }
bool brd_measurement_modifications_allowed() { return g_measurement_ok; }
bool brd_measurement_pause_for_settings() { return g_pause_ok; }
void brd_measurement_resume_after_settings(bool) {}
bool brd_io_is_charging() { return g_charging; }
bool brd_ota_is_busy() { return g_ota_busy; }

using namespace brd_settings;
using namespace brd_settings_usb;

static uint8_t g_sequence = 0U;

static std::string hex(const uint8_t *bytes, size_t length) {
    static const char digits[] = "0123456789ABCDEF";
    std::string text;
    for (size_t index = 0U; index < length; index++) {
        text += digits[bytes[index] >> 4U];
        text += digits[bytes[index] & 0x0FU];
    }
    return text;
}

static void advance_ms(uint32_t ms) { test_clock_us += static_cast<uint64_t>(ms) * 1000U; }

/* 模擬主 loop：USB 收發後由設定模組寫入 Flash。 */
static void loop_once() {
    brd_settings_usb_update();
    brd_settings_update();
    advance_ms(MAIN_LOOP_DELAY_MS);
}

/* 取出最後一筆回覆行，並確認其他輸出只有記錄文字。 */
static std::vector<uint8_t> take_reply() {
    const std::string marker = "BPX1<";
    const size_t start = test_usb::tx.rfind(marker);
    assert(start != std::string::npos);
    const size_t end = test_usb::tx.find('\n', start);
    assert(end == start + marker.size() + 2U * RESPONSE_SIZE);
    std::vector<uint8_t> reply;
    for (size_t index = 0U; index < RESPONSE_SIZE; index++) {
        reply.push_back(static_cast<uint8_t>(
            std::stoul(test_usb::tx.substr(start + marker.size() + 2U * index, 2U), nullptr, 16)));
    }
    test_usb::tx.clear();
    return reply;
}

static std::vector<uint8_t> exchange(uint8_t command, uint8_t parameter = 0U, uint32_t value = 0U,
                                     const char *line_end = "\n") {
    const uint8_t request[REQUEST_SIZE] = {0xC1U, 1U, command, ++g_sequence, parameter,
                                           static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U),
                                           static_cast<uint8_t>(value >> 16U)};
    test_usb::rx += "\nBPX1>" + hex(request, sizeof(request)) + line_end;
    loop_once();
    std::vector<uint8_t> reply = take_reply();
    assert(reply[0] == 0xC2U && reply[1] == 1U && reply[2] == command && reply[3] == g_sequence &&
           reply[5] == parameter);
    return reply;
}

/* BLE 側直接操作同一份模型，模擬另一個連線的草稿。 */
static Status ble_request(uint8_t command, uint8_t parameter = 0U, uint32_t value = 0U) {
    const uint8_t request[REQUEST_SIZE] = {0xC1U, 1U, command, 200U, parameter,
                                           static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8U), 0U};
    uint8_t reply[RESPONSE_SIZE];
    return brd_settings_process_request(request, sizeof(request), reply);
}

static void test_decoder() {
    Decoder decoder;
    uint8_t request[REQUEST_SIZE] = {};
    auto feed = [&](const std::string &text) {
        bool complete = false;
        for (char ch : text) { complete = decoder.push(static_cast<uint8_t>(ch), request) || complete; }
        return complete;
    };
    assert(feed("BPX1>c101300700000000\n"));
    assert(request[0] == 0xC1U && request[2] == 0x30U && request[3] == 7U);
    assert(feed("BPX1>C10102FF09010000\r\n") && request[3] == 0xFFU && request[4] == 9U);
    /* 記錄文字、前綴錯誤、長度不符、非十六進位與過長的行都忽略。 */
    assert(!feed("I (120) NimBLE: GAP procedure initiated\n"));
    assert(!feed("BPX2>c101300700000000\n"));
    assert(!feed("BPX1>c1013007000000\n"));
    assert(!feed("BPX1>c10130070000000g\n"));
    assert(!feed("BPX1>c101300700000000c101300700000000\n"));
    /* 過長的行之後下一行仍可正常解析。 */
    assert(feed("BPX1>c101300800000000\n") && request[3] == 8U);

    uint8_t reply[RESPONSE_SIZE] = {0xC2U, 1U, 0x30U, 8U, 0U, 0U, 'B', 'P', 'X'};
    char frame[FRAME_SIZE];
    encode_reply(reply, frame);
    const std::string text(frame, sizeof(frame));
    assert(text.rfind("\nBPX1<c20130080000425058", 0) == 0U && text.back() == '\n');

    assert(!make_identify_reply(request, "V12345678901", reply));
    assert(make_identify_reply(request, "V99.99.99", reply));
}

int main() {
    test_decoder();
    brd_settings_begin();
    brd_settings_usb_begin();
    brd_settings_usb_begin();
    assert(test_usb::installs == 1U);

    /* 識別：型號字首加版本，BPX PRO 網頁會拒絕這個格式。 */
    std::vector<uint8_t> reply = exchange(CMD_IDENTIFY);
    assert(reply[4] == OK);
    const std::string identity(reinterpret_cast<const char *>(reply.data() + 6U));
    assert(identity == std::string("BPX ") + PROJECT_FIRMWARE_VERSION);
    /* Windows 換行也接受；請求前的記錄文字不影響。 */
    test_usb::rx += "I (10) boot: partial log";
    reply = exchange(CMD_IDENTIFY, 0U, 0U, "\r\n");
    assert(reply[4] == OK);

    /* 讀取全部生效值。 */
    reply = exchange(CMD_READ_VALUES);
    const Values &active = brd_settings_get();
    assert(reply[4] == OK && reply[6] == active.mode && reply[9] == active.finish_percent);
    assert((reply[7] | (reply[8] << 8U)) == active.auto_min_rpm);
    assert((reply[11] | (reply[12] << 8U)) == active.battery_capacity_mah);
    assert((reply[13] | (reply[14] << 8U)) == active.hold_ms);
    assert((reply[15] | (reply[16] << 8U)) == active.charge_current_ma);
    assert(reply[17] == active.oled_rotation && reply[18] == 0U && reply[19] == 0U);

    /* 標頭錯誤交給設定模組回覆。 */
    const uint8_t bad[REQUEST_SIZE] = {0xC1U, 2U, CMD_IDENTIFY, 50U, 0U, 0U, 0U, 0U};
    test_usb::rx += "BPX1>" + hex(bad, sizeof(bad)) + "\n";
    loop_once();
    assert(take_reply()[4] == BAD_VERSION);

    /* 停用藍牙：SET、SAVE 先回 PENDING，寫入 Flash 後回 SAVED。 */
    assert(brd_settings_bluetooth_allowed(false));
    assert(exchange(CMD_DISCARD)[4] == OK && !brd_settings_usb_owns_draft());
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 1U)[4] == OK);
    assert(brd_settings_usb_owns_draft());
    reply = exchange(CMD_SAVE);
    const uint8_t save_sequence = g_sequence;
    assert(reply[4] == PENDING);
    assert(brd_settings_usb_owns_draft() && test_usb::tx.empty());
    loop_once();
    loop_once();
    reply = take_reply();
    assert(reply[2] == CMD_SAVE && reply[3] == save_sequence && reply[4] == SAVED);
    assert(!brd_settings_usb_owns_draft() && !brd_settings_completion_pending());
    assert(brd_settings_get().bluetooth_disabled == 1U);
    assert(brd_settings_bluetooth_disabled(false) && brd_settings_bluetooth_disabled(true));
    /* 儲存後短暫保留 BLE 送出結果，之後關閉。 */
    assert(brd_settings_bluetooth_allowed(false));
    advance_ms(SETTINGS_BLE_CLOSE_GRACE_MS);
    assert(!brd_settings_bluetooth_allowed(false));
    reply = exchange(CMD_READ_VALUES);
    assert(reply[18] == 1U);

    /* 重新開機從 NVS 讀回停用狀態。 */
    brd_settings_begin();
    assert(brd_settings_get().bluetooth_disabled == 1U && !brd_settings_bluetooth_allowed(false));

    /* BLE 有未保存的草稿時，USB 只能讀取。 */
    assert(ble_request(CMD_SET, PARAM_FINISH_PERCENT, 40U) == OK);
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == BUSY);
    assert(exchange(CMD_DISCARD)[4] == BUSY && brd_settings_model().staged().finish_percent == 40U);
    assert(exchange(CMD_GET)[4] == OK);
    assert(exchange(0x40U)[4] == BAD_COMMAND);
    assert(ble_request(CMD_DISCARD) == OK);

    /* BLE 的保存結果尚未取走時也不能修改。 */
    assert(ble_request(CMD_SET, PARAM_FINISH_PERCENT, 40U) == OK);
    assert(ble_request(CMD_SAVE) == PENDING);
    assert(exchange(CMD_SET, PARAM_MODE, 0U)[4] == BUSY);
    brd_settings_update();
    assert(brd_settings_completion_pending());
    assert(exchange(CMD_SET, PARAM_MODE, 0U)[4] == BUSY);
    uint8_t ble_completion[RESPONSE_SIZE];
    assert(brd_settings_take_completion(ble_completion) && ble_completion[3] == 200U);

    /* 量測中、低電或 OTA 進行中都拒絕修改。 */
    g_measurement_ok = false;
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == BUSY);
    g_measurement_ok = true;
    g_battery_ok = false;
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == BUSY);
    assert(exchange(CMD_IDENTIFY)[4] == OK);
    g_battery_ok = true;
    g_ota_busy = true;
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == BUSY);
    g_ota_busy = false;
    assert(!brd_settings_usb_owns_draft());

    /* RELEASE 放棄 USB 草稿；BLE 隨後可以修改。 */
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == OK && brd_settings_usb_owns_draft());
    assert(exchange(CMD_RELEASE)[4] == OK);
    assert(!brd_settings_usb_owns_draft() && !brd_settings_model().dirty());

    /* 網頁關閉沒有送 RELEASE：草稿逾時後放棄。 */
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == OK);
    advance_ms(SETTINGS_USB_DRAFT_TIMEOUT_MS - 10U);
    loop_once();
    assert(brd_settings_usb_owns_draft());
    advance_ms(10U);
    loop_once();
    assert(!brd_settings_usb_owns_draft() && !brd_settings_model().dirty());

    /* SAVE 後、寫入完成前 RELEASE：仍完成保存，但不再回覆結果。 */
    g_pause_ok = false;
    assert(exchange(CMD_SET, PARAM_BLUETOOTH_DISABLED, 0U)[4] == OK);
    assert(exchange(CMD_SAVE)[4] == PENDING);
    assert(exchange(CMD_RELEASE)[4] == OK && brd_settings_usb_owns_draft());
    g_pause_ok = true;
    loop_once();
    loop_once();
    assert(test_usb::tx.empty() && !brd_settings_usb_owns_draft());
    assert(brd_settings_get().bluetooth_disabled == 0U && brd_settings_bluetooth_allowed(false));

    /* 主機沒有讀取：回覆逾時後丟棄，之後的請求照常處理。 */
    test_usb::host_reading = false;
    test_usb::rx += "BPX1>c101300100000000\n";
    loop_once();
    loop_once();
    advance_ms(SETTINGS_USB_REPLY_TIMEOUT_MS);
    loop_once();
    test_usb::host_reading = true;
    loop_once();
    assert(test_usb::tx.empty());
    assert(exchange(CMD_IDENTIFY)[4] == OK);

    std::puts("PASS: USB settings framing, identify/read, Bluetooth disable save, draft ownership and timeouts.");
}
