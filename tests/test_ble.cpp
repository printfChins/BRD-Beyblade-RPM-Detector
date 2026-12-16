/* 真正 BLE 設定排程模組的封包、BUSY 與連線世代行為測試。 */
#include <cassert>
#include <cstdio>
#include "brd_ble_fake.h"
#include <freertos/queue.h>
#include "brd_config.h"
#include "brd_settings.h"
#include "brd_settings_ble.h"
#include "brd_ble_identity.h"
#include <map>
#include <string>
#include <vector>
uint64_t test_clock_us=1000000U;
void (*test_interrupts[32])(void *)={};
bool test_notify_ok=true;
/* 名稱 NVS host stub 與安全寫入窗口。 */
std::map<std::string, std::vector<uint8_t>> test_nvs;
unsigned test_flash_writes=0U;
bool test_flash_fail=false;
bool brd_battery_measurement_allowed() { return true; }
bool brd_measurement_pause_for_settings() { return true; }
void brd_measurement_resume_after_settings(bool) {}
static bool allowed=true;
static brd_settings::Manager model({0U,1U,30U,2000U,BATTERY_CAPACITY_200_MAH, OLED_MAX_HOLD_MS},60000U);
static bool completed=false;
static bool usb_owns=false;
bool brd_settings_usb_owns_draft() { return usb_owns; }
bool brd_measurement_capture_active() { return false; }
bool brd_measurement_modifications_allowed() { return allowed; }
const brd_settings::Manager &brd_settings_model() { return model; }
void brd_settings_discard_draft() { (void)model.discard_staged(); }
brd_settings::Status brd_settings_process_request(const uint8_t *data,size_t size,uint8_t *out) {
    return brd_settings::handle_request(model,data,size,allowed,out);
}
bool brd_settings_take_completion(uint8_t *out) {
    if(!completed) { return false; }
    completed=false;
    brd_settings::make_response(model,brd_settings::CMD_SAVE,model.save_sequence(),0U,
                               model.last_save_status(),out);
    return true;
}
static void step() { test_clock_us+=11000U; brd_settings_ble_update(); }
static void reconnect_during_dequeue() {
    brd_settings_ble_disconnected(7U);
    brd_settings_ble_connected(7U);

}
static brd_ble::Characteristic *race_rx = nullptr;
static void reconnect_and_save_during_dequeue() {
    reconnect_during_dequeue();
    test_ble::Peer peer(7U);
    const uint8_t bytes[8] = {0xC1U,1U,brd_settings::CMD_SAVE,12U,0U,0U,0U,0U};
    test_ble::write(race_rx, peer, bytes,sizeof(bytes));
}
int main() {
    brd_ble_identity_begin();
    auto &server=brd_ble::server();
    assert(server.initialize(BBP_DEVICE_NAME_DEFAULT, OTA_PREFERRED_MTU));
    assert(brd_settings_ble_create(&server));
    auto *rx=test_ble::characteristic(SETTINGS_REQUEST_UUID);
    auto *tx=test_ble::characteristic(SETTINGS_RESPONSE_UUID);
    /* 讀寫獨立 OLED display-page GATT，不改舊設定回覆尺寸。 */
    auto *page=test_ble::characteristic(SETTINGS_DISPLAY_PAGE_UUID);
    assert(page!=nullptr);
    test_ble::Peer peer(7U);
    brd_settings_ble_connected(7U);
    assert(brd_settings_ble_display_page()==BRD_DISPLAY_PAGE_MAIN);
    auto page_write=[&](uint8_t value) {
        test_ble::write(page, peer, &value,1U);
        test_ble::read(page, peer);
    };
    page_write(1U);
    assert(brd_settings_ble_display_page()==BRD_DISPLAY_PAGE_IR_TEST);
    assert(test_ble::value(page).size()==1U && test_ble::value(page)[0]==1U);
    page_write(2U); // 非法值必須忽略，READ 回前次合法值。
    assert(brd_settings_ble_display_page()==BRD_DISPLAY_PAGE_IR_TEST);
    assert(test_ble::value(page)[0]==1U);
    page_write(0U);
    assert(brd_settings_ble_display_page()==BRD_DISPLAY_PAGE_MAIN);
    page_write(1U);
    brd_settings_ble_disconnected(7U);
    assert(brd_settings_ble_display_page()==BRD_DISPLAY_PAGE_MAIN);
    brd_settings_ble_connected(7U);
    test_ble::read(page, peer);
    assert(test_ble::value(page)[0]==0U);

    test_ble::subscribe(tx, peer, 1U); step();
    auto write=[&](uint8_t op,uint8_t seq,uint8_t param=0U,uint32_t value=0U) {
        /* 依原 uint24 指令格式送出高位元組。 */
        uint8_t bytes[8]={0xC1U,1U,op,seq,param,static_cast<uint8_t>(value),
                          static_cast<uint8_t>(value >> 8U),static_cast<uint8_t>(value >> 16U)};
        test_ble::write(rx, peer, bytes,sizeof(bytes));
    };
    allowed=false;
    write(brd_settings::CMD_SET,1U,brd_settings::PARAM_MODE,1U); step();
    assert(test_ble::value(tx)[4]==brd_settings::BUSY && model.staged().mode==0U);
    write(brd_settings::CMD_GET,2U); step();
    assert(test_ble::value(tx)[4]==brd_settings::OK && test_ble::value(tx)[3]==2U);
    allowed=true; write(brd_settings::CMD_SET,3U,brd_settings::PARAM_MODE,1U);
    allowed=false; step(); // callback 入列後量測開始，主 loop 仍須拒絕。
    assert(test_ble::value(tx)[4]==brd_settings::BUSY && model.staged().mode==0U);
    allowed=true;
    // 即使持續訂閱且 Notify 一直失敗，超時後 GET 仍必須可以處理。
    test_notify_ok=false; write(brd_settings::CMD_GET,4U); step();
    write(brd_settings::CMD_GET,40U);
    test_clock_us += BBP_NOTIFY_TIMEOUT_MS * 1000U;
    step(); step();
    assert(test_ble::value(tx)[3]==40U);
    test_notify_ok=true; step();
    // Notify 失敗後改用 READ，不可讓排程卡死。
    test_notify_ok=false; write(brd_settings::CMD_GET,4U); step();
    test_ble::subscribe(tx, peer, 0U);
    write(brd_settings::CMD_SET,5U,brd_settings::PARAM_MODE,1U); step();
    assert(model.staged().mode==1U && test_ble::value(tx)[3]==5U);
    test_notify_ok=true; test_ble::subscribe(tx, peer, 1U); step();
    write(brd_settings::CMD_SAVE,6U); step();
    assert(model.pending() && test_ble::value(tx)[4]==brd_settings::PENDING);
    model.complete_save(true); completed=true; step();
    assert(test_ble::value(tx)[4]==brd_settings::SAVED && test_ble::value(tx)[3]==6U);
    write(brd_settings::CMD_SET,7U,brd_settings::PARAM_MODE,0U);
    brd_settings_ble_disconnected(7U); brd_settings_ble_connected(7U); step(); step();
    assert(model.staged().mode==1U); // 舊連線排入的 SET 不可套到新連線。
    write(brd_settings::CMD_SET,8U,brd_settings::PARAM_MODE,0U); step();
    assert(model.staged().mode==0U);
    brd_settings_ble_disconnected(7U); step();
    assert(model.staged().mode==1U); // 未 SAVE 草稿於斷線丟棄。
    brd_settings_ble_connected(7U); step();
    write(brd_settings::CMD_SET,9U,brd_settings::PARAM_MODE,0U); step();
    write(brd_settings::CMD_SAVE,10U);
    test_queue_receive_hook = reconnect_during_dequeue;
    step(); step(); // 讀取 link snapshot 後才斷線：舊 SAVE 不可接受。
    assert(!model.pending() && model.staged().mode==1U);
    write(brd_settings::CMD_SET,11U,brd_settings::PARAM_MODE,0U); step();
    race_rx = rx;
    test_queue_receive_hook = reconnect_and_save_during_dequeue;
    step(); // 新連線立即 SAVE，也不可繼承斷線前的草稿。
    assert(!model.pending() && model.staged().mode==1U);
    /* 真正 GATT 接受 300mAh uint24 設定，且回覆仍為 20 bytes。 */
    const uint8_t capacity_request[8] = {0xC1U, 1U, brd_settings::CMD_SET, 13U,
                                         brd_settings::PARAM_BATTERY_CAPACITY_MAH, 0x2CU, 0x01U, 0x00U};
    test_ble::write(rx, peer, capacity_request, sizeof(capacity_request));
    step();
    assert(model.staged().battery_capacity_mah == BATTERY_CAPACITY_300_MAH);
    assert(model.active().battery_capacity_mah == BATTERY_CAPACITY_200_MAH);
    assert(test_ble::value(tx).size() == brd_settings::RESPONSE_SIZE &&
           (test_ble::value(tx)[6] & 0x18U) == 0x10U);
    write(brd_settings::CMD_SAVE, 14U); step();
    assert(model.pending());
    model.complete_save(true); completed = true; step();
    assert(model.active().battery_capacity_mah == BATTERY_CAPACITY_300_MAH);
    assert((test_ble::value(tx)[6] & 0x18U) == 0x18U);
    /* 版本、250mAh、HOLD 及裝置名稱均以獨立 GATT 驗證。 */
    auto *fw=test_ble::characteristic(SETTINGS_FW_VERSION_UUID);
    auto *capacity=test_ble::characteristic(SETTINGS_BATTERY_CAPACITY_UUID);
    auto *hold=test_ble::characteristic(SETTINGS_HOLD_DURATION_UUID);
    auto *charge_current=test_ble::characteristic(SETTINGS_CHARGE_CURRENT_UUID);
    auto *oled_rotation=test_ble::characteristic(SETTINGS_OLED_ROTATION_UUID);
    auto *name=test_ble::characteristic(SETTINGS_DEVICE_NAME_UUID);
    auto *name_status=test_ble::characteristic(SETTINGS_DEVICE_NAME_STATUS_UUID);
    assert(fw && capacity && hold && charge_current && oled_rotation && name && name_status);
    test_ble::read(fw, peer);
    auto fwbytes=test_ble::value(fw);
    assert(std::string(fwbytes.begin(),fwbytes.end())==PROJECT_FIRMWARE_VERSION);
    test_ble::read(capacity, peer);
    assert(test_ble::value(capacity).size()==4U && test_ble::value(capacity)[0]==0x2CU);
    const uint8_t hold_request[8]={0xC1U,1U,brd_settings::CMD_SET,15U,
                                   brd_settings::PARAM_HOLD_MS,0xA0U,0x0FU,0U};
    test_ble::write(rx, peer, hold_request,sizeof(hold_request)); step();
    test_ble::read(hold, peer);
    assert(test_ble::value(hold).size()==4U && test_ble::value(hold)[2]==0xA0U && test_ble::value(hold)[3]==0x0FU);
    const uint8_t capacity_250_request[8]={0xC1U,1U,brd_settings::CMD_SET,16U,
        brd_settings::PARAM_BATTERY_CAPACITY_MAH,0xFAU,0U,0U};
    test_ble::write(rx, peer, capacity_250_request,sizeof(capacity_250_request)); step();
    test_ble::read(capacity, peer);
    assert(test_ble::value(capacity)[2]==0xFAU && test_ble::value(capacity)[3]==0U);
    write(brd_settings::CMD_SAVE,17U); step();
    assert(model.pending()); model.complete_save(true); completed=true; step();
    assert(model.active().hold_ms==4000U && model.active().battery_capacity_mah==250U);
    test_ble::read(capacity, peer);
    assert(test_ble::value(capacity)[0]==0xFAU && test_ble::value(capacity)[2]==0xFAU);
    /* READ 特徵讀回 active/staged 16-bit，C1 SET/SAVE 不變。 */
    write(brd_settings::CMD_SET, 31U, brd_settings::PARAM_CHARGE_CURRENT_MA, 175U); step();
    write(brd_settings::CMD_SET, 32U, brd_settings::PARAM_OLED_ROTATION, 1U); step();
    test_ble::read(charge_current, peer);
    assert(test_ble::value(charge_current).size()==4U && test_ble::value(charge_current)[2]==175U);
    test_ble::read(oled_rotation, peer);
    assert(test_ble::value(oled_rotation).size()==4U && test_ble::value(oled_rotation)[2]==1U);
    write(brd_settings::CMD_SAVE, 33U); step();
    assert(model.pending()); model.complete_save(true); completed=true; step();
    test_ble::read(charge_current, peer);
    assert(test_ble::value(charge_current)[0]==175U);
    test_ble::read(oled_rotation, peer);
    assert(test_ble::value(oled_rotation)[0]==1U);
    test_ble::read(name, peer);
    auto old_name=test_ble::value(name);
    assert(std::string(old_name.begin(),old_name.end())=="BEYBLADE_TOOL01");
    const char renamed[]="BEYBLADE_TOOL77";
    test_ble::write(name, peer, reinterpret_cast<const uint8_t *>(renamed),sizeof(renamed)-1U);
    test_ble::read(name_status, peer);
    assert(test_ble::value(name_status)[0]==BRD_BLE_NAME_PENDING);
    brd_ble_identity_update();
    test_ble::read(name_status, peer);
    assert(test_ble::value(name_status)[0]==BRD_BLE_NAME_SAVED);
    test_ble::read(name, peer);
    auto new_name=test_ble::value(name);
    assert(std::string(new_name.begin(),new_name.end())==renamed);

    /* 大容量 SET 與 SAVE 前後都以實際 GATT READ 檢查 LE 格式。 */
    auto assert_capacity_read = [&](uint8_t active_low, uint8_t active_high,
                                    uint8_t staged_low, uint8_t staged_high) {
        test_ble::read(capacity, peer);
        const auto bytes = test_ble::value(capacity);
        assert(bytes.size() == 4U && bytes[0] == active_low && bytes[1] == active_high &&
               bytes[2] == staged_low && bytes[3] == staged_high);
    };
    write(brd_settings::CMD_SET, 18U, brd_settings::PARAM_BATTERY_CAPACITY_MAH, 500U); step();
    assert(test_ble::value(tx)[4] == brd_settings::OK);
    assert_capacity_read(0xFAU, 0x00U, 0xF4U, 0x01U);
    write(brd_settings::CMD_SAVE, 19U); step();
    assert(model.pending()); model.complete_save(true); completed = true; step();
    assert(test_ble::value(tx)[4] == brd_settings::SAVED);
    assert_capacity_read(0xF4U, 0x01U, 0xF4U, 0x01U);
    write(brd_settings::CMD_SET, 20U, brd_settings::PARAM_BATTERY_CAPACITY_MAH, 1000U); step();
    assert(test_ble::value(tx)[4] == brd_settings::OK);
    assert_capacity_read(0xF4U, 0x01U, 0xE8U, 0x03U);
    write(brd_settings::CMD_SAVE, 21U); step();
    assert(model.pending()); model.complete_save(true); completed = true; step();
    assert(test_ble::value(tx)[4] == brd_settings::SAVED);
    assert_capacity_read(0xE8U, 0x03U, 0xE8U, 0x03U);

    /* 停用藍牙以 c757000c 讀回生效／草稿值。 */
    auto *bluetooth_disabled=test_ble::characteristic(SETTINGS_BLUETOOTH_DISABLED_UUID);
    assert(bluetooth_disabled);
    write(brd_settings::CMD_SET, 22U, brd_settings::PARAM_BLUETOOTH_DISABLED, 1U); step();
    assert(test_ble::value(tx)[4] == brd_settings::OK);
    test_ble::read(bluetooth_disabled, peer);
    assert(test_ble::value(bluetooth_disabled) == std::vector<uint8_t>({0U, 0U, 1U, 0U}));
    write(brd_settings::CMD_DISCARD, 23U); step();
    assert(model.staged().bluetooth_disabled == 0U);

    /* USB 持有草稿：BLE 只能讀取，斷線不放棄 USB 草稿，也不取走 USB 的保存結果。 */
    usb_owns = true;
    assert(model.active().mode == 1U && model.stage(brd_settings::PARAM_MODE, 0U) == brd_settings::OK);
    write(brd_settings::CMD_SET, 24U, brd_settings::PARAM_MODE, 2U); step();
    assert(test_ble::value(tx)[3] == 24U && test_ble::value(tx)[4] == brd_settings::BUSY);
    assert(model.staged().mode == 0U);
    write(brd_settings::CMD_SAVE, 25U); step();
    assert(test_ble::value(tx)[4] == brd_settings::BUSY && !model.pending());
    write(brd_settings::CMD_GET, 26U); step();
    assert(test_ble::value(tx)[3] == 26U && test_ble::value(tx)[4] == brd_settings::OK);
    brd_settings_ble_disconnected(7U); step();
    brd_settings_ble_connected(7U); step();
    assert(model.staged().mode == 0U);
    assert(model.request_save(27U) == brd_settings::PENDING);
    model.complete_save(true); completed = true; step(); step();
    assert(completed && model.active().mode == 0U);
    usb_owns = false; step();
    assert(!completed);

    /* BLE 停止後，無人接收的保存結果直接丟棄，USB 才能繼續修改。 */
    brd_settings_ble_stop();
    completed = true; step();
    assert(!completed);
    puts("PASS: settings GATT, fw/read, capacity SET/SAVE/READ, HOLD, name save, link generations, "
         "Bluetooth disable read and USB draft ownership.");
}
