#include "brd_ble_transport.h"

#include <atomic>
#include <cstring>
#include "esp_bt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

namespace brd_ble {

namespace {
constexpr char Tag[] = "brd_ble";
constexpr size_t ServiceCount = 3;
/* 設定服務目前 11 個特徵（c7570002～c757000c）。 */
constexpr size_t MaxServiceCharacteristics = 12;
constexpr size_t CharacteristicCount = ServiceCount * MaxServiceCharacteristics;
constexpr size_t MaxWriteLength = 246;
portMUX_TYPE value_mux = portMUX_INITIALIZER_UNLOCKED;
}

struct Transport {
    bool initialized = false;
    bool host_running = false;
    uint8_t own_address_type = 0;
    bool address_ready = false;
    StaticSemaphore_t synchronized_storage{};
    StaticSemaphore_t stopped_storage{};
    SemaphoreHandle_t synchronized = nullptr;
    SemaphoreHandle_t stopped = nullptr;
    std::atomic<uint16_t> connected_handle{NoConnection};
    Server server;
    ServerCallbacks *callbacks = nullptr;
    size_t service_count = 0;
    size_t characteristic_count = 0;
    Service services[ServiceCount] = {};
    Characteristic characteristics[CharacteristicCount] = {};
    ble_uuid_any_t advertised_uuid{};
    ble_uuid_any_t service_uuids[ServiceCount] = {};
    ble_uuid_any_t characteristic_uuids[CharacteristicCount] = {};
    ble_gatt_svc_def service_defs[ServiceCount + 1] = {};
    ble_gatt_chr_def characteristic_defs[ServiceCount][MaxServiceCharacteristics + 1] = {};
    size_t per_service_count[ServiceCount] = {};

    Service *addService(const char *uuid);
    Characteristic *addCharacteristic(size_t index, const char *uuid, uint16_t properties, size_t max_length);
    void clearDefinitions();
    static int access(uint16_t handle, uint16_t attr, ble_gatt_access_ctxt *ctxt, void *arg);
    static int gapEvent(ble_gap_event *event, void *arg);
    static void hostTask(void *arg);
    static void onSync();
};

static Transport transport;

Service *Transport::addService(const char *uuid) {
    if (!initialized || host_running || service_count == ServiceCount) { return nullptr; }
    const size_t index = service_count;
    if (ble_uuid_from_str(&service_uuids[index], uuid) != 0) { return nullptr; }
    service_defs[index].type = BLE_GATT_SVC_TYPE_PRIMARY;
    service_defs[index].uuid = &service_uuids[index].u;
    service_defs[index].characteristics = characteristic_defs[index];
    services[index].index_ = index;
    ++service_count;
    return &services[index];
}

Characteristic *Transport::addCharacteristic(size_t index, const char *uuid, uint16_t properties, size_t max_length) {
    if (!initialized || host_running || index >= service_count || characteristic_count == CharacteristicCount ||
        per_service_count[index] == MaxServiceCharacteristics || !max_length || max_length > MaxWriteLength ||
        ((properties & Read) && max_length > Characteristic::ValueCapacity)) { return nullptr; }
    auto &native_uuid = characteristic_uuids[characteristic_count];
    if (ble_uuid_from_str(&native_uuid, uuid) != 0) { return nullptr; }

    auto &characteristic = characteristics[characteristic_count++];
    characteristic.max_length_ = max_length;
    auto &definition = characteristic_defs[index][per_service_count[index]++];
    definition.uuid = &native_uuid.u;
    definition.access_cb = &Transport::access;
    definition.arg = &characteristic;
    definition.val_handle = &characteristic.handle_;
    if (properties & Read) { definition.flags |= BLE_GATT_CHR_F_READ; }
    if (properties & Write) { definition.flags |= BLE_GATT_CHR_F_WRITE; }
    if (properties & WriteWithoutResponse) { definition.flags |= BLE_GATT_CHR_F_WRITE_NO_RSP; }
    if (properties & Notify) { definition.flags |= BLE_GATT_CHR_F_NOTIFY; }
    return &characteristic;
}

void Transport::clearDefinitions() {
    callbacks = nullptr;
    service_count = characteristic_count = 0;
    for (auto &characteristic : characteristics) { characteristic = {}; }
    std::memset(service_defs, 0, sizeof(service_defs));
    std::memset(characteristic_defs, 0, sizeof(characteristic_defs));
    std::memset(per_service_count, 0, sizeof(per_service_count));
    connected_handle.store(NoConnection);
    address_ready = false;
}

int Transport::access(uint16_t handle, uint16_t, ble_gatt_access_ctxt *ctxt, void *arg) {
    auto &characteristic = *static_cast<Characteristic *>(arg);
    const Connection info{handle, ble_att_mtu(handle)};
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        const uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
        if (length > characteristic.max_length_) { return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN; }
        uint8_t value[MaxWriteLength];
        if (os_mbuf_copydata(ctxt->om, 0, length, value) != 0) { return BLE_ATT_ERR_UNLIKELY; }
        if (characteristic.callbacks_) { characteristic.callbacks_->onWrite(&characteristic, info, value, length); }
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (characteristic.callbacks_) { characteristic.callbacks_->onRead(&characteristic, info); }
        uint8_t value[Characteristic::ValueCapacity];
        portENTER_CRITICAL(&value_mux);
        const uint16_t length = characteristic.read_length_;
        std::memcpy(value, characteristic.read_value_, length);
        portEXIT_CRITICAL(&value_mux);
        return os_mbuf_append(ctxt->om, value, length) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

int Transport::gapEvent(ble_gap_event *event, void *arg) {
    auto &state = *static_cast<Transport *>(arg);
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            const uint16_t handle = event->connect.conn_handle;
            state.connected_handle.store(handle);
            if (state.callbacks) { state.callbacks->onConnect(&state.server, {handle, ble_att_mtu(handle)}); }
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT: {
        const uint16_t handle = event->disconnect.conn.conn_handle;
        if (state.connected_handle.load() == handle) { state.connected_handle.store(NoConnection); }
        if (state.callbacks) { state.callbacks->onDisconnect(&state.server, {handle, 0}, event->disconnect.reason); }
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        for (size_t i = 0; i < state.characteristic_count; ++i) {
            auto &characteristic = state.characteristics[i];
            if (characteristic.handle_ == event->subscribe.attr_handle && characteristic.callbacks_) {
                const uint16_t handle = event->subscribe.conn_handle;
                const uint16_t value = (event->subscribe.cur_notify ? 1U : 0U) |
                                       (event->subscribe.cur_indicate ? 2U : 0U);
                characteristic.callbacks_->onSubscribe(&characteristic, {handle, ble_att_mtu(handle)}, value);
                break;
            }
        }
        break;
    default:
        break;
    }
    return 0;
}

void Transport::hostTask(void *arg) {
    auto &state = *static_cast<Transport *>(arg);
    nimble_port_run();
    xSemaphoreGive(state.stopped);
    vTaskDelete(nullptr);
}

void Transport::onSync() {
    if (!transport.address_ready) {
        transport.address_ready = ble_hs_id_infer_auto(0, &transport.own_address_type) == 0;
    }
    xSemaphoreGive(transport.synchronized);
}

void Characteristic::setCallbacks(CharacteristicCallbacks *callbacks) { callbacks_ = callbacks; }

void Characteristic::setValue(const uint8_t *bytes, size_t length) {
    if (length > ValueCapacity || length > max_length_) { return; }
    portENTER_CRITICAL(&value_mux);
    std::memcpy(read_value_, bytes, length);
    read_length_ = length;
    portEXIT_CRITICAL(&value_mux);
}

bool Characteristic::notify(const uint8_t *bytes, size_t length, uint16_t connection) const {
    if (!handle_ || length > max_length_ || length + 3U > ble_att_mtu(connection)) { return false; }
    auto *packet = ble_hs_mbuf_from_flat(bytes, length);
    // NimBLE owns and frees packet regardless of the result.
    return packet && ble_gatts_notify_custom(connection, handle_, packet) == 0;
}

Characteristic *Service::createCharacteristic(const char *uuid, uint16_t properties, size_t max_length) {
    return transport.addCharacteristic(index_, uuid, properties, max_length);
}

bool Server::initialize(const char *name, uint16_t mtu) {
    if (transport.initialized) { return false; }
    if (nimble_port_init() != ESP_OK) { return false; }
    transport.initialized = true;
    transport.synchronized = xSemaphoreCreateBinaryStatic(&transport.synchronized_storage);
    transport.stopped = xSemaphoreCreateBinaryStatic(&transport.stopped_storage);
    ble_hs_cfg.sync_cb = &Transport::onSync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_svc_gap_device_name_set(name) != 0 || ble_att_set_preferred_mtu(mtu) != 0) {
        stop();
        return false;
    }
    return true;
}

bool Server::initialized() const { return transport.initialized; }

bool Server::setName(const char *name) {
    return transport.initialized && ble_svc_gap_device_name_set(name) == 0;
}

void Server::stop() {
    if (!transport.initialized) { return; }
    if (transport.host_running) {
        if (nimble_port_stop() != 0) {
            ESP_LOGE(Tag, "Could not stop NimBLE host");
            return;
        }
        xSemaphoreTake(transport.stopped, portMAX_DELAY);
        transport.host_running = false;
    }
    if (nimble_port_deinit() != ESP_OK) { ESP_LOGE(Tag, "Could not deinitialize NimBLE"); }
    vSemaphoreDelete(transport.stopped);
    vSemaphoreDelete(transport.synchronized);
    transport.clearDefinitions();
    transport.initialized = false;
}

Service *Server::createService(const char *uuid) { return transport.addService(uuid); }

void Server::setCallbacks(ServerCallbacks *callbacks) { transport.callbacks = callbacks; }

bool Server::start(const char *advertised_uuid) {
    if (!transport.initialized || transport.host_running ||
        ble_uuid_from_str(&transport.advertised_uuid, advertised_uuid) != 0 ||
        transport.advertised_uuid.u.type != BLE_UUID_TYPE_128 || ble_gatts_count_cfg(transport.service_defs) != 0 ||
        ble_gatts_add_svcs(transport.service_defs) != 0) { return false; }

    transport.host_running = xTaskCreatePinnedToCore(&Transport::hostTask, "nimble_host", NIMBLE_HS_STACK_SIZE,
        &transport, configMAX_PRIORITIES - 4, nullptr, NIMBLE_CORE) == pdPASS;
    return transport.host_running && xSemaphoreTake(transport.synchronized, pdMS_TO_TICKS(1000)) == pdTRUE &&
           transport.address_ready;
}

bool Server::startAdvertising() {
    if (!transport.host_running || !ble_hs_synced()) { return false; }

    ble_hs_adv_fields advertising{};
    advertising.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    // NimBLE retains pointers to these fields for automatic connection reattempts.
    advertising.uuids128 = &transport.advertised_uuid.u128;
    advertising.num_uuids128 = 1;
    advertising.uuids128_is_complete = 1;
    ble_hs_adv_fields scan_response{};
    const char *name = ble_svc_gap_device_name();
    scan_response.name = reinterpret_cast<const uint8_t *>(name);
    scan_response.name_len = std::strlen(name);
    scan_response.name_is_complete = 1;
    if (ble_gap_adv_set_fields(&advertising) != 0 || ble_gap_adv_rsp_set_fields(&scan_response) != 0) { return false; }

    ble_gap_adv_params parameters{};
    parameters.conn_mode = BLE_GAP_CONN_MODE_UND;
    parameters.disc_mode = BLE_GAP_DISC_MODE_GEN;
    return ble_gap_adv_start(transport.own_address_type, nullptr, BLE_HS_FOREVER, &parameters,
                             &Transport::gapEvent, &transport) == 0;
}

bool Server::isAdvertising() const { return transport.host_running && ble_gap_adv_active(); }

void Server::stopAdvertising() {
    if (isAdvertising()) { (void)ble_gap_adv_stop(); }
}

void Server::disconnect(uint16_t connection) { (void)ble_gap_terminate(connection, BLE_ERR_REM_USER_CONN_TERM); }

bool Server::setPower(int8_t dbm) {
    if (!transport.initialized || dbm < 0 || dbm > 9 || dbm % 3 != 0) { return false; }
    const auto level = static_cast<esp_power_level_t>(ESP_PWR_LVL_N0 + dbm / 3);
    const bool default_set = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, level) == ESP_OK;
    const bool advertising_set = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, level) == ESP_OK;
    const uint16_t handle = transport.connected_handle.load();
    const bool connection_set = handle == NoConnection ||
        esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, handle, level) == ESP_OK;
    return default_set && advertising_set && connection_set;
}

Server &server() { return transport.server; }

} // namespace brd_ble
