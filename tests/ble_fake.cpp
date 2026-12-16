/* Host replacement for main/brd_ble_transport.cpp with the same limits on lengths. */
#include "brd_ble_fake.h"

#include <cstring>
#include <deque>
#include <map>

namespace brd_ble {
struct Transport {
    static CharacteristicCallbacks *callbacks(Characteristic *c) { return c->callbacks_; }
    static void configure(Characteristic *c, size_t max_length) {
        c->max_length_ = static_cast<uint16_t>(max_length);
        c->handle_ = 1U;
    }
    static size_t max_length(const Characteristic *c) { return c->max_length_; }
    static std::vector<uint8_t> value(const Characteristic *c) {
        return std::vector<uint8_t>(c->read_value_, c->read_value_ + c->read_length_);
    }
    static size_t capacity() { return Characteristic::ValueCapacity; }
};
} // namespace brd_ble

namespace {
/* Same limits as main/brd_ble_transport.cpp. */
constexpr size_t ServiceCount = 3U;
constexpr size_t MaxServiceCharacteristics = 12U;
constexpr size_t MaxWriteLength = 246U;
struct State {
    std::deque<brd_ble::Characteristic> characteristics;
    std::deque<brd_ble::Service> services;
    std::map<std::string, brd_ble::Characteristic *> by_uuid;
    std::map<const brd_ble::Characteristic *, uint16_t> properties;
    std::map<const brd_ble::Service *, size_t> per_service;
    std::map<const brd_ble::Characteristic *, std::vector<std::vector<uint8_t>>> sent;
    std::vector<uint16_t> disconnects;
    brd_ble::ServerCallbacks *callbacks = nullptr;
    bool initialized = false, started = false, advertising = false;
};
State &state() {
    static State value;
    return value;
}
brd_ble::Server g_server;
} // namespace

namespace brd_ble {

void Characteristic::setCallbacks(CharacteristicCallbacks *callbacks) { callbacks_ = callbacks; }

void Characteristic::setValue(const uint8_t *bytes, size_t length) {
    if (length > ValueCapacity || length > max_length_) { return; }
    std::memcpy(read_value_, bytes, length);
    read_length_ = static_cast<uint16_t>(length);
}

bool Characteristic::notify(const uint8_t *bytes, size_t length, uint16_t) const {
    if (!handle_ || length > max_length_ || length + 3U > test_negotiated_mtu) { return false; }
    test_notify_attempts++;
    if (!test_notify_ok) { return false; }
    state().sent[this].emplace_back(bytes, bytes + length);
    return true;
}

Characteristic *Service::createCharacteristic(const char *uuid, uint16_t properties, size_t max_length) {
    auto &s = state();
    if (!s.initialized || s.started || max_length == 0U || max_length > MaxWriteLength ||
        ((properties & Read) && max_length > Transport::capacity()) ||
        s.per_service[this] == MaxServiceCharacteristics) { return nullptr; }
    ++s.per_service[this];
    auto &characteristic = s.characteristics.emplace_back();
    Transport::configure(&characteristic, max_length);
    s.by_uuid[uuid] = &characteristic;
    s.properties[&characteristic] = properties;
    return &characteristic;
}

bool Server::initialize(const char *name, uint16_t) {
    auto &s = state();
    if (s.initialized || !test_ble_init_ok) { return false; }
    s.initialized = true;
    test_gap_name = name;
    return true;
}

bool Server::setName(const char *name) {
    if (test_set_device_name_hook != nullptr) {
        auto hook = test_set_device_name_hook;
        test_set_device_name_hook = nullptr;
        hook();
    }
    if (!state().initialized || !test_device_name_ok) { return false; }
    test_gap_name = name;
    return true;
}

bool Server::initialized() const { return state().initialized; }

void Server::stop() {
    auto &s = state();
    if (!s.initialized) { return; }
    ++test_deinit_calls;
    s = State{};
}

Service *Server::createService(const char *) {
    auto &s = state();
    if (!s.initialized || s.started || s.services.size() == ServiceCount) { return nullptr; }
    return &s.services.emplace_back();
}

void Server::setCallbacks(ServerCallbacks *callbacks) { state().callbacks = callbacks; }

bool Server::start(const char *) {
    auto &s = state();
    if (!s.initialized || s.started) { return false; }
    s.started = true;
    return true;
}

bool Server::startAdvertising() {
    auto &s = state();
    if (!s.started || !test_advertising_start_ok) { return false; }
    s.advertising = true;
    test_scan_name = test_gap_name;
    return true;
}

bool Server::isAdvertising() const { return state().started && state().advertising; }

void Server::stopAdvertising() {
    if (test_advertising_stop_hook != nullptr) {
        auto hook = test_advertising_stop_hook;
        test_advertising_stop_hook = nullptr;
        hook();
    }
    state().advertising = false;
}

void Server::disconnect(uint16_t connection) { state().disconnects.push_back(connection); }

bool Server::setPower(int8_t dbm) { return state().initialized && dbm >= 0 && dbm <= 9 && dbm % 3 == 0; }

Server &server() { return g_server; }

} // namespace brd_ble

namespace test_ble {

brd_ble::Characteristic *characteristic(const char *uuid) {
    const auto found = state().by_uuid.find(uuid);
    return found == state().by_uuid.end() ? nullptr : found->second;
}

uint16_t properties(const brd_ble::Characteristic *characteristic) { return state().properties.at(characteristic); }

void write(brd_ble::Characteristic *characteristic, const Peer &peer, const uint8_t *bytes, size_t length) {
    /* ATT rejects writes longer than the declared maximum before any callback runs. */
    if (length > brd_ble::Transport::max_length(characteristic)) { return; }
    auto *callbacks = brd_ble::Transport::callbacks(characteristic);
    if (callbacks != nullptr) { callbacks->onWrite(characteristic, peer.connection(), bytes, length); }
}

void read(brd_ble::Characteristic *characteristic, const Peer &peer) {
    auto *callbacks = brd_ble::Transport::callbacks(characteristic);
    if (callbacks != nullptr) { callbacks->onRead(characteristic, peer.connection()); }
}

void subscribe(brd_ble::Characteristic *characteristic, const Peer &peer, uint16_t value) {
    auto *callbacks = brd_ble::Transport::callbacks(characteristic);
    if (callbacks != nullptr) { callbacks->onSubscribe(characteristic, peer.connection(), value); }
}

std::vector<uint8_t> value(const brd_ble::Characteristic *characteristic) {
    return brd_ble::Transport::value(characteristic);
}

std::vector<std::vector<uint8_t>> &sent(const brd_ble::Characteristic *characteristic) {
    return state().sent[characteristic];
}

void connect(const Peer &peer) {
    state().advertising = false;
    if (state().callbacks != nullptr) { state().callbacks->onConnect(&g_server, peer.connection()); }
}

void disconnect(const Peer &peer, int reason) {
    if (state().callbacks != nullptr) { state().callbacks->onDisconnect(&g_server, {peer.handle, 0U}, reason); }
}

bool advertising() { return g_server.isAdvertising(); }

void stop_advertising() { state().advertising = false; }

std::vector<uint16_t> &disconnect_requests() { return state().disconnects; }

} // namespace test_ble
