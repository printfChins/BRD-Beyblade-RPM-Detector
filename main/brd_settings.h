/*
    RAM / Flash 設定入口，全部由 setup 或主 loop 呼叫。
*/
#ifndef BRD_SETTINGS_H
#define BRD_SETTINGS_H
#include "brd_settings_model.h"
void brd_settings_begin(void);
const brd_settings::Values &brd_settings_get(void);
const brd_settings::Manager &brd_settings_model(void);
brd_settings::Status brd_settings_process_request(const uint8_t *data, size_t length,
                                                  uint8_t out[brd_settings::RESPONSE_SIZE]);
void brd_settings_discard_draft(void);
void brd_settings_update(void);
bool brd_settings_take_completion(uint8_t out[brd_settings::RESPONSE_SIZE]);
/* 保存結果尚未被 BLE 或 USB 取走。 */
bool brd_settings_completion_pending(void);
/* 生效設定要求關閉 BLE：停用藍牙，或充電中且啟用「充電時關閉 BLE」。不含保存後的緩衝時間。 */
bool brd_settings_bluetooth_disabled(bool charging);
/* 是否可以啟動或保持 BLE；保存後短暫保留 BLE 以送出結果。 */
bool brd_settings_bluetooth_allowed(bool charging);
/* BLE 更名重新廣播前，確認設定 Flash 交易已完成。 */
bool brd_settings_save_pending(void);
#endif
