/*
    USB 設定的文字封包：與 BLE 相同的 8 bytes 請求與 20 bytes 回覆，以十六進位文字逐行傳送。
    請求一行 `BPX1>` + 16 個十六進位字元，回覆一行 `BPX1<` + 40 個十六進位字元。
    同一條 USB 序列也輸出 ESP-IDF 記錄，主機只取符合格式的行。
    本檔不依賴 ESP-IDF，可在主機測試。
*/
#ifndef BRD_SETTINGS_USB_PROTOCOL_H
#define BRD_SETTINGS_USB_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#include "brd_settings_model.h"

namespace brd_settings_usb {
/* 只有 USB 使用的命令，與 BLE 設定命令 1～5 共用請求格式。 */
enum Command : uint8_t {
    /* 回覆 byte 6～19 為 `BPX V主.次.修`（不足補 0），讓主機確認型號與版本。 */
    CMD_IDENTIFY = 0x30U,
    /* 回覆 byte 6～19 為全部生效值，配置見 make_values_reply。 */
    CMD_READ_VALUES = 0x31U,
    /* 主機關閉連線前送出：放棄 USB 草稿，不取消已接受的 SAVE。 */
    CMD_RELEASE = 0x32U
};
/* 型號字首；BPX PRO 的識別回覆只有版本，靠這段字首區分兩代產品。 */
constexpr char PRODUCT_TAG[] = "BPX ";
constexpr size_t IDENTITY_SIZE = brd_settings::RESPONSE_SIZE - 6U;
constexpr char REQUEST_PREFIX[] = "BPX1>";
/* 回覆前加換行，避免接在未換行的記錄後面。 */
constexpr char REPLY_PREFIX[] = "\nBPX1<";
constexpr size_t FRAME_SIZE = (sizeof(REPLY_PREFIX) - 1U) + 2U * brd_settings::RESPONSE_SIZE + 1U;

/* 逐 byte 解析請求行；不符合格式的行整行忽略。 */
class Decoder {
public:
    Decoder();
    /* 收到換行且整行格式正確時回傳 true，並寫入 8 bytes 請求。 */
    bool push(uint8_t byte, uint8_t out[brd_settings::REQUEST_SIZE]);
private:
    static constexpr size_t LINE_SIZE = (sizeof(REQUEST_PREFIX) - 1U) + 2U * brd_settings::REQUEST_SIZE;
    /* 多留一格給 Windows 換行的 '\r'。 */
    char line_[LINE_SIZE + 1U];
    size_t length_;
    bool overflow_;
    bool parse(uint8_t out[brd_settings::REQUEST_SIZE]) const;
};

/* 產生一整行回覆（含開頭與結尾換行），長度固定 FRAME_SIZE。 */
void encode_reply(const uint8_t reply[brd_settings::RESPONSE_SIZE], char out[FRAME_SIZE]);
/* `C2 01 CMD SEQ OK PARAM`，其餘補 0。 */
void make_control_reply(const uint8_t request[brd_settings::REQUEST_SIZE],
                        uint8_t out[brd_settings::RESPONSE_SIZE]);
/* 版本字串放不下時回傳 false，out 不變。 */
bool make_identify_reply(const uint8_t request[brd_settings::REQUEST_SIZE], const char *version,
                         uint8_t out[brd_settings::RESPONSE_SIZE]);
/*
    byte 6 模式、7～8 AUTO 轉速、9 結束門檻、10 充電時關閉 BLE、11～12 電池容量、
    13～14 HOLD、15～16 充電電流、17 螢幕方向、18 停用藍牙、19 保留 0。
*/
void make_values_reply(const uint8_t request[brd_settings::REQUEST_SIZE],
                       const brd_settings::Values &values, uint8_t out[brd_settings::RESPONSE_SIZE]);
/* 是否為指定序號的 SAVE 最終結果（SAVED 或 FLASH_ERROR）。 */
bool is_save_completion(const uint8_t reply[brd_settings::RESPONSE_SIZE], uint8_t sequence);
} // namespace brd_settings_usb
#endif
