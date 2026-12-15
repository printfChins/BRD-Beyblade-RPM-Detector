/* Test control surface for the fake brd_ble transport (tests/ble_fake.cpp). */
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "brd_ble_transport.h"

extern bool test_notify_ok;
inline unsigned test_notify_attempts = 0U;
inline unsigned test_deinit_calls = 0U;
inline bool test_ble_init_ok = true, test_advertising_start_ok = true, test_device_name_ok = true;
inline std::string test_gap_name, test_scan_name;
inline void (*test_advertising_stop_hook)() = nullptr;
inline void (*test_set_device_name_hook)() = nullptr;
inline uint16_t test_negotiated_mtu = 23U;

namespace test_ble {
struct Peer {
    uint16_t handle;
    explicit Peer(uint16_t value) : handle(value) {}
    brd_ble::Connection connection() const { return {handle, test_negotiated_mtu}; }
};
brd_ble::Characteristic *characteristic(const char *uuid);
uint16_t properties(const brd_ble::Characteristic *characteristic);
void write(brd_ble::Characteristic *characteristic, const Peer &peer, const uint8_t *bytes, size_t length);
inline void write(brd_ble::Characteristic *characteristic, const Peer &peer, const std::vector<uint8_t> &bytes) {
    write(characteristic, peer, bytes.data(), bytes.size());
}
void read(brd_ble::Characteristic *characteristic, const Peer &peer);
void subscribe(brd_ble::Characteristic *characteristic, const Peer &peer, uint16_t value);
std::vector<uint8_t> value(const brd_ble::Characteristic *characteristic);
std::vector<std::vector<uint8_t>> &sent(const brd_ble::Characteristic *characteristic);
/* A connection ends advertising, as on the controller. */
void connect(const Peer &peer);
void disconnect(const Peer &peer, int reason);
bool advertising();
void stop_advertising();
std::vector<uint16_t> &disconnect_requests();
} // namespace test_ble
