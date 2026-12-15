#pragma once

#include <stddef.h>
#include <stdint.h>

namespace brd_ble {

constexpr uint16_t NoConnection = UINT16_MAX;

enum Property : uint16_t { Read = 1U, Write = 2U, WriteWithoutResponse = 4U, Notify = 8U };

struct Connection {
    uint16_t handle;
    uint16_t mtu;
};

class Characteristic;
class Server;
struct Transport;

class CharacteristicCallbacks {
public:
    virtual void onRead(Characteristic *, const Connection &) {}
    virtual void onWrite(Characteristic *, const Connection &, const uint8_t *, size_t) {}
    virtual void onSubscribe(Characteristic *, const Connection &, uint16_t) {}
protected:
    ~CharacteristicCallbacks() = default;
};

class ServerCallbacks {
public:
    virtual void onConnect(Server *, const Connection &) = 0;
    virtual void onDisconnect(Server *, const Connection &, int reason) = 0;
protected:
    ~ServerCallbacks() = default;
};

class Characteristic {
public:
    void setCallbacks(CharacteristicCallbacks *callbacks);
    void setValue(const uint8_t *bytes, size_t length);
    bool notify(const uint8_t *bytes, size_t length, uint16_t connection) const;

private:
    friend struct Transport;
    static constexpr size_t ValueCapacity = 32U;
    CharacteristicCallbacks *callbacks_ = nullptr;
    uint16_t handle_ = 0;
    uint16_t max_length_ = 0;
    uint16_t read_length_ = 0;
    uint8_t read_value_[ValueCapacity] = {};
};

class Service {
public:
    Characteristic *createCharacteristic(const char *uuid, uint16_t properties, size_t max_length);

private:
    friend struct Transport;
    size_t index_ = 0;
};

class Server {
public:
    bool initialize(const char *name, uint16_t mtu);
    /* 更新 GAP 名稱；下次 startAdvertising() 的 Scan Response 使用新名稱。 */
    bool setName(const char *name);
    bool initialized() const;
    void stop();
    Service *createService(const char *uuid);
    void setCallbacks(ServerCallbacks *callbacks);
    bool start(const char *advertised_uuid);
    bool startAdvertising();
    bool isAdvertising() const;
    void stopAdvertising();
    void disconnect(uint16_t connection);
    bool setPower(int8_t dbm);
};

Server &server();

} // namespace brd_ble
