/*
    USB Serial/JTAG 設定通道：網頁以 USB 有線讀寫裝置參數，藍牙停用時也能使用。
    全部由主 loop 呼叫。USB 持有草稿或等待保存結果時，BLE 只能讀取設定。
*/
#ifndef BRD_SETTINGS_USB_H
#define BRD_SETTINGS_USB_H
void brd_settings_usb_begin(void);
void brd_settings_usb_update(void);
/* USB 有未保存的草稿，或已送出 SAVE 但尚未取得結果。 */
bool brd_settings_usb_owns_draft(void);
#endif
