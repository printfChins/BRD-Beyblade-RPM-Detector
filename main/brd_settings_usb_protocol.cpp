#include "brd_settings_usb_protocol.h"

#include <cstring>

namespace brd_settings_usb {
static int hex_digit(char value) {
    if (value >= '0' && value <= '9') { return value - '0'; }
    if (value >= 'a' && value <= 'f') { return value - 'a' + 10; }
    if (value >= 'A' && value <= 'F') { return value - 'A' + 10; }
    return -1;
}
static void put_u16(uint8_t *out, uint16_t value) {
    out[0] = static_cast<uint8_t>(value);
    out[1] = static_cast<uint8_t>(value >> 8U);
}

Decoder::Decoder() : line_(), length_(0U), overflow_(false) {}

bool Decoder::push(uint8_t byte, uint8_t out[brd_settings::REQUEST_SIZE]) {
    if (byte == '\n') {
        const bool complete = !overflow_ && parse(out);
        length_ = 0U;
        overflow_ = false;
        return complete;
    }
    if (length_ == sizeof(line_)) { overflow_ = true; }
    if (!overflow_) { line_[length_++] = static_cast<char>(byte); }
    return false;
}

bool Decoder::parse(uint8_t out[brd_settings::REQUEST_SIZE]) const {
    size_t end = length_;
    if (end != 0U && line_[end - 1U] == '\r') { end--; }
    constexpr size_t prefix_length = sizeof(REQUEST_PREFIX) - 1U;
    if (end != LINE_SIZE || memcmp(line_, REQUEST_PREFIX, prefix_length) != 0) { return false; }
    uint8_t decoded[brd_settings::REQUEST_SIZE];
    for (size_t index = 0U; index < brd_settings::REQUEST_SIZE; index++) {
        const int high = hex_digit(line_[prefix_length + 2U * index]);
        const int low = hex_digit(line_[prefix_length + 2U * index + 1U]);
        if (high < 0 || low < 0) { return false; }
        decoded[index] = static_cast<uint8_t>(high * 16 + low);
    }
    memcpy(out, decoded, sizeof(decoded));
    return true;
}

void encode_reply(const uint8_t reply[brd_settings::RESPONSE_SIZE], char out[FRAME_SIZE]) {
    static const char hex[] = "0123456789abcdef";
    constexpr size_t prefix_length = sizeof(REPLY_PREFIX) - 1U;
    memcpy(out, REPLY_PREFIX, prefix_length);
    for (size_t index = 0U; index < brd_settings::RESPONSE_SIZE; index++) {
        out[prefix_length + 2U * index] = hex[reply[index] >> 4U];
        out[prefix_length + 2U * index + 1U] = hex[reply[index] & 0x0FU];
    }
    out[FRAME_SIZE - 1U] = '\n';
}

void make_control_reply(const uint8_t request[brd_settings::REQUEST_SIZE],
                        uint8_t out[brd_settings::RESPONSE_SIZE]) {
    memset(out, 0, brd_settings::RESPONSE_SIZE);
    out[0] = 0xC2U; out[1] = 1U; out[2] = request[2]; out[3] = request[3];
    out[4] = brd_settings::OK; out[5] = request[4];
}

bool make_identify_reply(const uint8_t request[brd_settings::REQUEST_SIZE], const char *version,
                         uint8_t out[brd_settings::RESPONSE_SIZE]) {
    constexpr size_t tag_length = sizeof(PRODUCT_TAG) - 1U;
    const size_t version_length = version == nullptr ? 0U : strlen(version);
    if (version_length == 0U || tag_length + version_length > IDENTITY_SIZE) { return false; }
    make_control_reply(request, out);
    memcpy(out + 6U, PRODUCT_TAG, tag_length);
    memcpy(out + 6U + tag_length, version, version_length);
    return true;
}

void make_values_reply(const uint8_t request[brd_settings::REQUEST_SIZE],
                       const brd_settings::Values &values, uint8_t out[brd_settings::RESPONSE_SIZE]) {
    make_control_reply(request, out);
    out[6] = values.mode;
    put_u16(out + 7U, values.auto_min_rpm);
    out[9] = values.finish_percent;
    out[10] = values.charging_ble_off;
    put_u16(out + 11U, values.battery_capacity_mah);
    put_u16(out + 13U, values.hold_ms);
    put_u16(out + 15U, values.charge_current_ma);
    out[17] = values.oled_rotation;
    out[18] = values.bluetooth_disabled;
}

bool is_save_completion(const uint8_t reply[brd_settings::RESPONSE_SIZE], uint8_t sequence) {
    return reply[0] == 0xC2U && reply[1] == 1U && reply[2] == brd_settings::CMD_SAVE &&
           reply[3] == sequence && reply[5] == 0U &&
           (reply[4] == brd_settings::SAVED || reply[4] == brd_settings::FLASH_ERROR);
}
} // namespace brd_settings_usb
