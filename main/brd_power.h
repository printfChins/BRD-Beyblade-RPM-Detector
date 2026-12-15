/* CPU 動態調頻：READY / 採樣 / OTA 固定 80 MHz，其餘閒置時降頻。 */
#ifndef BRD_POWER_H
#define BRD_POWER_H

/* 建立 80 MHz 鎖後才啟用調頻；任一步失敗則維持固定 80 MHz。 */
void brd_power_begin(void);
/* true 持有 80 MHz 鎖，false 釋放；重複呼叫相同值不重複取放。 */
void brd_power_set_full_speed(bool required);

#endif
