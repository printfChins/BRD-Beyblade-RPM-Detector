/* OTA 主 loop、BLE 生命週期與 OLED 唯讀介面。 */
#ifndef BRD_OTA_H
#define BRD_OTA_H
#include "brd_ota_protocol.h"
namespace brd_ble { class Server; }
struct brd_ota_display_t {
    bool active, verifying;
    brd_ota::Phase phase;
    uint8_t percent;
};
/*
 * 從 Arduino 時期的 V1.5.x 經 OTA 升級時，裝置沿用舊 bootloader，它啟用了 rollback：
 * 新韌體第一次開機是「待確認」，沒有確認的話下次開機會退回舊版。
 * 開機初始化完成後呼叫，確認目前執行的韌體可用。
 */
void brd_ota_confirm_running_image(void);
bool brd_ota_create(brd_ble::Server *server);
void brd_ota_connected(uint16_t handle);
void brd_ota_disconnected(uint16_t handle);
void brd_ota_stop(void);
void brd_ota_update(void);
bool brd_ota_is_busy(void);
brd_ota_display_t brd_ota_get_display(void);
#endif
