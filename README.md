<img width="1920" height="867" alt="BPX" src="https://github.com/user-attachments/assets/655eba31-ed9b-49fe-b402-1c46c1ff5b95" />

# BPX 韌體

第一代戰鬥陀螺轉速器 BPX（Beyblade RPM Detector）的開源韌體。ESP32-C3，使用 ESP-IDF 5.5.1 建置。

- 版本號只寫在 `version.txt`。ESP-IDF 把它讀成 `PROJECT_VER`，再以 `PROJECT_FIRMWARE_VERSION` 傳給程式。
- Flash 4 MB，分區見 `partitions.csv`：兩個 OTA 應用程式分區、NVS 和 Core Dump。
- OTA 映像標記沿用 V1.x 的 `BRD_BPX_OTA_IMAGE_V1_C3`。BPX PRO 的映像不能寫入本機。

## 更新韌體

不需要安裝開發環境：用瀏覽器開啟[韌體更新網站](https://printfchins.github.io/BPX-PRO-Web/bpx/)，以 USB 或 BLE 更新。USB 燒錄寫入完整映像，會清除裝置設定；BLE OTA 只更新應用程式。

## 建置

```powershell
.\idf.cmd build
.\idf.cmd -p COMx flash monitor
```

`idf.cmd` 內設定了本機 ESP-IDF 5.5.1 與 Python 環境路徑，換電腦時請修改這兩個路徑。也可以在 ESP-IDF 終端執行 `idf.py build`。

| 輸出 | 用途 |
| --- | --- |
| `build/BRD_BPX.bin` | 應用程式，用於 BLE OTA |
| `build/BRD_BPX_USB.bin` | 4 MB 完整映像，USB 從 `0x0` 寫入 |

## BLE

預設名稱 `BEYBLADE_TOOL01`，一次只接受一個連線。

| 服務 | UUID | 特徵 |
| --- | --- | --- |
| 量測 | `55c40000-f8eb-11ec-b939-0242ac120002` | `55c4f002`：量測封包通知與指令寫入 |
| 設定 | `c7570001-9040-4c7b-87b1-086ef858ace7` | `c7570002`～`c757000b`：設定請求與回應、顯示頁、韌體版本、裝置名稱、電池容量、保持時間、充電電流、螢幕方向 |
| OTA | `c7570010-9040-4c7b-87b1-086ef858ace7` | `c7570011` 控制、`c7570012` 資料、`c7570013` 狀態、`c7570014` 產品型號、`c7570015` 韌體版本 |

`c7570014` 與 `c7570015` 從 V2.0.0 起提供，都是唯讀，讓連線端不必先送指令就能確認型號與版本。

## 主機測試

```powershell
python tests\run_host_tests.py             # 全部
python tests\run_host_tests.py test_ble    # 指定項目
```

需要 Visual Studio 2022 C++ 建置工具；找不到 `cl.exe` 時，腳本會自動載入 `vcvars64.bat`。ESP-IDF 與硬體的替身標頭放在 `tests/stubs/`，BLE 傳輸層的替身是 `tests/ble_fake.cpp`。

## 外殼

`STL/` 放外殼的 3D 列印檔：頂殼、底板、開關與左右卡扣。

## 授權

GPL-3.0，見 `LICENSE`。
