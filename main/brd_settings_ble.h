/* 設定 BLE 服務的建立、連線事件與主迴圈排程。 */
#ifndef BRD_SETTINGS_BLE_H
#define BRD_SETTINGS_BLE_H
#include <stdint.h>
namespace brd_ble { class Server; }
bool brd_settings_ble_create(brd_ble::Server *server);
void brd_settings_ble_connected(uint16_t handle);
void brd_settings_ble_disconnected(uint16_t handle);
void brd_settings_ble_stop(void);
void brd_settings_ble_update(void);
/* OLED 即時頁面，僅 RAM；掉線自動回 MAIN。 */
uint8_t brd_settings_ble_display_page(void);
#endif
