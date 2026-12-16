/*
    USB 設定通道：解析 `BPX1>` 請求行，回覆 `BPX1<` 行。
    設定命令 1～5 與 BLE 共用同一份設定模型；同時間只有一個通道能修改草稿。
    主機一次只送一筆請求，收到回覆後才送下一筆，因此回覆送出前不讀取新請求。
*/
#include <cstring>
#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>

#include "brd_config.h"
#include "brd_ota.h"
#include "brd_settings.h"
#include "brd_settings_usb.h"
#include "brd_settings_usb_protocol.h"
#include "brd_time.h"

using namespace brd_settings_usb;

static_assert(sizeof(PRODUCT_TAG) - 1U + sizeof(PROJECT_FIRMWARE_VERSION) - 1U <= IDENTITY_SIZE,
              "Firmware version is too long for the USB identify reply.");

static bool g_ready = false;
/* USB 改過草稿且尚未保存或放棄。 */
static bool g_owns_draft = false;
/* USB 的 SAVE 已被接受，等待 Flash 寫入結果。 */
static bool g_save_pending = false;
static uint8_t g_save_sequence = 0U;
/* 主機已釋放連線：結果照常取走，但不再回覆。 */
static bool g_drop_save_reply = false;
static uint32_t g_draft_touched_ms = 0U;
static Decoder g_decoder;
static char g_frame[FRAME_SIZE] = {};
static bool g_reply_ready = false;
static uint32_t g_reply_started_ms = 0U;

static void discard_usb_draft(void) {
    if (!g_owns_draft) { return; }
    brd_settings_discard_draft();
    g_owns_draft = false;
}

static void queue_reply(const uint8_t reply[brd_settings::RESPONSE_SIZE]) {
    encode_reply(reply, g_frame);
    g_reply_ready = true;
    g_reply_started_ms = brd_millis();
}

static void send_reply(void) {
    if (!g_reply_ready) { return; }
    const bool sent = usb_serial_jtag_write_bytes(g_frame, sizeof(g_frame), 0) ==
                      static_cast<int>(sizeof(g_frame));
    /* 主機沒有讀取時緩衝區會滿；逾時後放棄這筆回覆，不阻塞主 loop。 */
    if (sent || static_cast<uint32_t>(brd_millis() - g_reply_started_ms) >= SETTINGS_USB_REPLY_TIMEOUT_MS) {
        g_reply_ready = false;
    }
}

static void handle_settings_command(const uint8_t request[brd_settings::REQUEST_SIZE],
                                    uint8_t reply[brd_settings::RESPONSE_SIZE]) {
    const uint8_t command = request[2];
    const brd_settings::Manager &model = brd_settings_model();
    const bool known = command >= brd_settings::CMD_GET && command <= brd_settings::CMD_DISCARD;
    const bool read_only = command == brd_settings::CMD_GET;
    /* BLE 正在編輯草稿或等待保存結果時，USB 不能修改。電量與量測狀態由設定模組檢查。 */
    const bool another_draft = !g_owns_draft && model.dirty();
    const bool allowed = !brd_ota_is_busy() && !another_draft && !g_save_pending &&
                         !brd_settings_save_pending() && !brd_settings_completion_pending();
    brd_settings::Status status;
    if (read_only || !known || allowed) {
        status = brd_settings_process_request(request, brd_settings::REQUEST_SIZE, reply);
    } else {
        status = brd_settings::BUSY;
        brd_settings::make_response(model, command, request[3], request[4], status, reply);
    }
    if (read_only || !known) { return; }
    if (status == brd_settings::PENDING) {
        g_owns_draft = true;
        g_save_pending = true;
        g_save_sequence = request[3];
        g_drop_save_reply = false;
    } else if (status == brd_settings::OK || status == brd_settings::SAVED) {
        g_owns_draft = model.dirty();
    }
    g_draft_touched_ms = brd_millis();
}

static void handle_request(const uint8_t request[brd_settings::REQUEST_SIZE]) {
    uint8_t reply[brd_settings::RESPONSE_SIZE] = {};
    const bool valid_header = request[0] == 0xC1U && request[1] == 1U;
    const uint8_t command = request[2];
    if (valid_header && command == CMD_IDENTIFY) {
        (void)make_identify_reply(request, PROJECT_FIRMWARE_VERSION, reply);
    } else if (valid_header && command == CMD_READ_VALUES) {
        make_values_reply(request, brd_settings_get(), reply);
    } else if (valid_header && command == CMD_RELEASE) {
        discard_usb_draft();
        g_drop_save_reply = g_save_pending;
        make_control_reply(request, reply);
    } else {
        /* 標頭錯誤也交給設定模組，回覆 BAD_MAGIC / BAD_VERSION。 */
        handle_settings_command(request, reply);
    }
    queue_reply(reply);
}

void brd_settings_usb_begin(void) {
    if (g_ready) { return; }
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    if (usb_serial_jtag_driver_install(&config) != ESP_OK) { return; }
    /* 主控台記錄改經驅動程式輸出，避免與設定回覆同時存取硬體 FIFO。 */
    usb_serial_jtag_vfs_use_driver();
    g_ready = true;
}

bool brd_settings_usb_owns_draft(void) { return g_owns_draft || g_save_pending; }

void brd_settings_usb_update(void) {
    if (!g_ready) { return; }
    send_reply();
    if (g_reply_ready) { return; }
    if (g_save_pending) {
        uint8_t reply[brd_settings::RESPONSE_SIZE];
        if (brd_settings_completion_pending() && brd_settings_take_completion(reply)) {
            g_save_pending = false;
            g_owns_draft = brd_settings_model().dirty();
            if (is_save_completion(reply, g_save_sequence) && !g_drop_save_reply) {
                queue_reply(reply);
                send_reply();
                return;
            }
        }
    } else if (g_owns_draft) {
        if (!brd_settings_model().dirty()) {
            g_owns_draft = false;
        } else if (static_cast<uint32_t>(brd_millis() - g_draft_touched_ms) >= SETTINGS_USB_DRAFT_TIMEOUT_MS) {
            discard_usb_draft();
        }
    }
    uint8_t bytes[64];
    for (size_t total = 0U; total < SETTINGS_USB_READ_LIMIT && !g_reply_ready; total += sizeof(bytes)) {
        const int count = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), 0);
        if (count <= 0) { break; }
        for (int index = 0; index < count; index++) {
            uint8_t request[brd_settings::REQUEST_SIZE];
            /* 回覆尚未送出時忽略後續請求；主機會逾時重送。 */
            if (g_decoder.push(bytes[index], request) && !g_reply_ready) { handle_request(request); }
        }
    }
    send_reply();
}
