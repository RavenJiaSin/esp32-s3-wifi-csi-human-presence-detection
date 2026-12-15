# ESP32-S3 Wi-Fi CSI Human Presence Detection

## 專案構想

本專案以一塊 ESP32-S3 與既有的 2.4 GHz Wi-Fi 路由器建立室內感測鏈路。ESP32-S3 對預設閘道送出 ICMP Echo Request，接收路由器的 Wi-Fi 封包時取得通道狀態資訊（CSI），再透過 USB Serial 傳給 Windows 電腦。電腦保存每筆原始序列資料，離線解析 I/Q、計算振幅並檢查資料品質。

第一階段要驗證固定房間內 `Empty`／`Occupied` 的可分性，包含人體靜止與走動。後續採集會把無人、靜止及走動分開標記，並以獨立採集時段切分訓練與測試。三位已知人員辨識是第二階段，等存在偵測達到驗收門檻再評估。

截至 2026-12-15，**T01–T06 已完成，T07 待執行**。目前已驗證編譯、燒錄、路由器回包、CSI 擷取與離線重播。人體存在偵測的可分性待 T07 採集後評估。

| 工作區檔案 | 用途 |
| --- | --- |
| [分階段專案規劃](ESP32-S3_WiFi_CSI_分階段專案規劃.md) | 專案範圍、實驗與階段驗收條件 |
| [實作任務與進度紀錄](ESP32-S3_WiFi_CSI_實作任務與進度紀錄.md) | T01–T09 任務狀態、實測證據與本機路徑 |
| [離線重播程式](T06_CSI/replay_csi.py) | 檢查原始檔雜湊、CSV 欄位、I/Q 陣列、序號與時間戳 |
| [T06 統計](T06_CSI/csi-replay-summary.json) · [CSI 振幅時序圖](T06_CSI/csi-amplitude.png) | 首次 60 秒擷取的驗收結果 |

## 環境與硬體配置

| 項目 | 已驗證配置 |
| --- | --- |
| 開發板與模組 | ESP32-S3-DevKitM-1 v1.0、ESP32-S3-MINI-1 v1.1 |
| 晶片與 Flash | ESP32-S3 QFN56 revision v0.2、8 MB Flash |
| USB 連線 | 板上的 **ESP32-S3 USB Port**、可傳輸資料的 USB 線、晶片內建 USB Serial/JTAG |
| Windows 序列埠 | `COM12`，拔插驗證。硬體 ID `USB\VID_303A&PID_1001&MI_00`，驅動 `usbser.inf` |
| 路由器 | 2.4 GHz 測試 Wi-Fi、WPA2-Personal、DHCP IPv4，閘道回應 ICMP Echo Request。本次實測使用頻道 6 |
| 韌體工具 | Windows PowerShell 7、Git、ESP-IDF v6.1.1，目標 `esp32s3`。使用 Espressif Installation Manager（EIM）0.23.4 安裝 |
| Python | 擷取使用 ESP-IDF 的 Python 虛擬環境和 `pyserial` 3.5。離線重播使用 Anaconda Python 3.12.7、NumPy 1.26.4、Matplotlib 3.9.2 |
| Router CSI 範例 | Espressif `esp-csi` commit `8633d67152db2808f141cc1595970aa9cf406045` 的 `csi_recv_router` 測試副本 |

部署時固定路由器、開發板及天線朝向。換電腦、USB 接孔或線材後用拔插重新確認 COM 編號。ESP32-S3-DevKitM-1 的板卡圖有標示原生 USB 與 USB-to-UART 接孔。 [Espressif 板卡與接孔說明](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitm-1/user_guide.html#description-of-components)

## 逐步部署

目前這台電腦已完成步驟 1–4，板上為 T05 的 Router CSI 韌體。重播既有 60 秒原始檔可直接從步驟 6 開始。

### 1. 安裝並啟用 ESP-IDF

在新電腦安裝 Git、Python 和 Espressif EIM，透過 EIM 選擇 ESP-IDF **v6.1.1** 與 **ESP32-S3** 工具鏈。選用純 ASCII 的 SDK 與韌體專案路徑。本機 SDK 位於 `%LOCALAPPDATA%\Espressif\ESP-IDF\v6.1.1\esp-idf`，工具位於 `C:\Espressif\tools`。 [Espressif EIM 安裝說明](https://docs.espressif.com/projects/idf-im-ui/en/latest/cli_installation.html)

安裝完成後，開啟 EIM 產生的 ESP-IDF PowerShell 捷徑，或在本機新 PowerShell 載入已驗證的啟用腳本。其他電腦以安裝器產生的腳本路徑為準。從工作區開始時，可先保存工作區路徑給後續步驟使用。

```powershell
$workspace = (Get-Location).Path
$env:PYTHONUTF8 = '1'
. "$env:LOCALAPPDATA\Espressif\activate-esp-idf-v6.1.1.ps1\Microsoft.v6.1.1.PowerShell_profile.ps1"
idf.py --version
$projects = Join-Path $env:LOCALAPPDATA 'Espressif\projects'
New-Item -ItemType Directory -Path $projects -Force | Out-Null
```

確認輸出為 `ESP-IDF v6.1.1`。`PYTHONUTF8` 套用到目前 PowerShell，可在含中文路徑的工作區使用 Python；實際韌體編譯在上述純 ASCII 目錄下進行。

### 2. 確認 USB、COM 埠與基本燒錄

1. 用資料線接板上的 ESP32-S3 USB Port。在裝置管理員查看「連接埠（COM 和 LPT）」，或執行下列 PnP 查詢。
2. 拔線後確認該埠消失，插回同一接孔後確認它重新出現。將 `$port` 設為這次實際看到的 COM 編號。
3. 新板初次部署先測 `hello_world`。燒錄會覆寫板上的應用程式，先確認原有韌體可覆寫。

```powershell
pnputil.exe /enum-devices /connected /class Ports
$port = 'COM12'

$hello = Join-Path $projects 'T04-hello-world'
if (!(Test-Path -LiteralPath $hello)) {
    Copy-Item -LiteralPath "$env:IDF_PATH\examples\get-started\hello_world" -Destination $hello -Recurse
    @('CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y', 'CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y') |
        Set-Content -LiteralPath (Join-Path $hello 'sdkconfig.defaults') -Encoding ascii
}
Set-Location -LiteralPath $hello
idf.py set-target esp32s3
idf.py build
idf.py -p $port flash
idf.py -p $port monitor
```

各命令成功後再執行下一行。Monitor 顯示 `Hello world!` 及晶片資訊即通過基本檢查，按 `Ctrl+]` 離開。範例會自行重啟並再次印出訊息。

### 3. 準備 Router CSI 韌體

本機已驗證的副本位於 `%LOCALAPPDATA%\Espressif\projects\T05-router-csi\csi_recv_router`。若該目錄已存在，使用其中已調整的程式，接著設定 Wi-Fi。全新部署時，先取出固定 commit 的官方原始碼並複製範例。 [固定版本的官方範例](https://github.com/espressif/esp-csi/tree/8633d67152db2808f141cc1595970aa9cf406045/examples/get-started/csi_recv_router)

```powershell
$t05 = Join-Path $projects 'T05-router-csi'
$source = Join-Path $t05 'esp-csi'
$router = Join-Path $t05 'csi_recv_router'
if (!(Test-Path -LiteralPath $router)) {
    New-Item -ItemType Directory -Path $t05 -Force | Out-Null
    git init $source
    git -C $source fetch --depth 1 https://github.com/espressif/esp-csi.git 8633d67152db2808f141cc1595970aa9cf406045
    git -C $source checkout --detach FETCH_HEAD
    Copy-Item -LiteralPath (Join-Path $source 'examples\get-started\csi_recv_router') -Destination $router -Recurse
}
Set-Location -LiteralPath $router
```

對新複製的範例做以下相容調整，再執行 `set-target`。已配置的本機副本已包含這些調整。

1. 在 `sdkconfig.defaults` 移除舊的 `CONFIG_ESP32_WIFI_CSI_ENABLED`、`CONFIG_ESP_CONSOLE_UART`、`CONFIG_ESP_CONSOLE_UART_*` 與 `CONFIG_CONSOLE_UART_BAUDRATE` 設定。保留 `921600` 的 monitor 設定，加入下列三項。

   ```text
   CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y
   CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y
   CONFIG_ESP_WIFI_CSI_ENABLED=y
   ```

2. `esp_csi_gain_ctrl` 0.1.5 缺少 ESP-IDF 6.1 的 ESP32-S3 預編譯庫。本專案在本機副本移除 `main/idf_component.yml` 的 `esp_csi_gain_ctrl` 依賴，再從 `main/app_main.c` 移除同名標頭和 `CONFIG_FORCE_GAIN`／`CONFIG_GAIN_CONTROL` 定義。於 `wifi_csi_rx_cb()` 將從 `float compensate_gain = 1.0f;` 起至後面的 `#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6 ...` 之前的增益區段替換為 `const float compensate_gain = 1.0f;`。將該 `#if` 分支印出的 `fft_gain, agc_gain` 參數改成 `0, 0`，以維持該分支的 CSV 欄位。保留 ESP32-S3 的陣列輸出與 `first_word` 欄位。 [Espressif 增益補償元件](https://components.espressif.com/components/espressif/esp_csi_gain_ctrl)
3. 為了從韌體直接確認閘道真的有回包，在 `wifi_ping_router_start()` 前加入以下 `on_ping_success` 回呼，再把函式內的 `esp_ping_callbacks_t cbs = { 0 };` 換成 `esp_ping_callbacks_t cbs = { .on_ping_success = log_first_gateway_reply };`。

   ```c
   static void log_first_gateway_reply(esp_ping_handle_t handle, void *args)
   {
       (void)handle;
       (void)args;
       static bool logged;
       if (!logged) {
           logged = true;
           ESP_LOGI(TAG, "T05: gateway ICMP echo reply received");
       }
   }
   ```

### 4. 設定 Wi-Fi、編譯、燒錄與驗收

在 Router CSI 專案目錄設定 `esp32s3`。`set-target` 適用於全新副本或要變更晶片目標時，執行後再輸入 Wi-Fi 設定。對已配置的副本直接執行 `idf.py menuconfig` 修改 Wi-Fi。

```powershell
idf.py set-target esp32s3
idf.py menuconfig
```

1. 在 `Example Connection Configuration` 啟用 Wi-Fi，填入 **2.4 GHz 測試 SSID 與密碼**，儲存後退出。`sdkconfig` 與韌體映像含有 Wi-Fi 設定，留在本機。
2. 確認 COM 編號與電腦目前接上的板子一致，再依序編譯、燒錄和開啟 monitor。

   ```powershell
   idf.py build
   idf.py -p $port flash
   idf.py -p $port monitor
   ```

3. 開機日誌應先回報取得 DHCP IPv4 位址及閘道地址，再出現 `T05: gateway ICMP echo reply received`，接著持續顯示 `CSI_DATA`。在每列尾端可見帶引號的整數陣列，本機驗收時 `len` 為 `128`，與陣列長度相符。只取得 DHCP 位址時，先確認測試 AP 的閘道允許 ICMP Echo 回包。若無序列輸出，再核對 COM 埠及韌體是否選用 USB Serial/JTAG 主控台。
4. 按 `Ctrl+]` 關閉 monitor，釋放 COM 埠給 60 秒擷取。

### 5. 擷取 60 秒原始 CSI

以下命令在已啟用 ESP-IDF 的 PowerShell 執行。擷取程式直接保存收到的序列位元組，並另外記錄擷取時間、長度及 SHA-256，供重播核對。每次用不同時間戳命名，原始序列檔留在本機，因為紀錄含來源 AP 的硬體位址。

```powershell
$capture = Join-Path $projects 'T06-capture'
$captureId = Get-Date -Format 'yyyyMMdd-HHmmss'
New-Item -ItemType Directory -Path $capture -Force | Out-Null
$rawLog = Join-Path $capture "csi-serial-$captureId.log"
$metadata = Join-Path $capture "capture-$captureId.json"
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
@'
from datetime import datetime
from hashlib import sha256
import json
from pathlib import Path
import sys
from time import monotonic

import serial

port_name, log_file, meta_file = sys.argv[1:]
port = serial.Serial(baudrate=921600, timeout=0.04)
port.port = port_name
port.dtr = False
port.rts = False
log_path = Path(log_file)
with port, log_path.open('xb') as raw:
    port.reset_input_buffer()
    started_at = datetime.now().astimezone().isoformat(timespec='seconds')
    start = monotonic()
    while monotonic() - start < 60:
        raw.write(port.read(min(max(port.in_waiting, 1), 65536)))
    duration = monotonic() - start

data = log_path.read_bytes()
if not data:
    raise SystemExit(f'No serial data received on {port_name}')
metadata = {'port': port_name, 'baud_setting': port.baudrate, 'start_local': started_at,
            'capture_seconds': duration, 'bytes': len(data), 'sha256': sha256(data).hexdigest()}
Path(meta_file).write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf-8')
print(log_path)
print(meta_file)
'@ | & $idfPython - $port $rawLog $metadata
```

### 6. 離線重播、驗證與繪圖

在另一個具備 NumPy 和 Matplotlib 的 Python 3.12 PowerShell 中，從工作區執行。若分析環境尚未安裝相依套件，可執行 `python -m pip install numpy==1.26.4 matplotlib==3.9.2`。以下以已保存的 T06 紀錄為例。重播新檔案時，替換前兩個輸入檔名，並指定新的輸出目錄以保留既有結果。

```powershell
$capture = Join-Path $env:LOCALAPPDATA 'Espressif\projects\T06-capture'
python .\T06_CSI\replay_csi.py `
    (Join-Path $capture 'csi-serial-20261215.log') `
    (Join-Path $capture 'capture-20261215.json') `
    .\T06_CSI
```

重播會輸出 `csi-replay-summary.json` 與 `csi-amplitude.png`。有效封包率以有效列數除以電腦實際擷取秒數，最長間隔以相鄰有效列的裝置 `local_timestamp` 計算。序號缺口反映有效紀錄中缺少的範例 `id`，可能與解析錯誤列重疊。振幅取每組 I/Q 的 `sqrt(I² + Q²)`，圖中顯示由 0 起算的 I/Q 配對位置 8、20、44。 [ESP32-S3 的 CSI 陣列與子載波說明](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html#wi-fi-channel-state-information)

## 開發日誌

| 日期 | 任務 | 開發結果 |
| --- | --- | --- |
| 2026-12-15 | T01–T02 環境盤點 | 確認 Windows 上既有工具，安裝 ESP-IDF v6.1.1 與 ESP32-S3 工具鏈，並以 `idf.py --version` 驗收。 |
| 2026-12-15 | T03 硬體檢查 | 核對開發板與模組標示。拔插驗證 USB Serial/JTAG 對應 `COM12`，`esptool` 讀出晶片 revision v0.2。 |
| 2026-12-15 | T04 最小燒錄 | 編譯並燒錄 `hello_world`，Bootloader、分割表與應用程式通過寫入雜湊校驗，擷取到兩次 `Hello world!`。 |
| 2026-12-15 | T05 Router CSI | 調整 ESP-IDF 6.1 的增益補償相容問題，啟用原生 USB 主控台。板子連上頻道 6 並收到閘道回包，約 8 秒取得 872 筆有效 CSI，每筆 128 個 I/Q 整數。 |
| 2026-12-15 | T06 60 秒擷取 | 保存 2,848,252 bytes 原始資料。重播得到 6,368 筆有效 CSI，106.13 筆／秒，解析成功率 99.97%，最長間隔 371.551 ms。1 處序號缺口涵蓋 4 個序號，2 列解析失敗。已產出第一張振幅時序圖。 |

下一階段 T07 會固定鏈路並重複採集無人、靜止和走動情境，驗證人在靜止時的訊號差異能否跨場次重現。各次採集的時間、條件與結果記在 [實作任務與進度紀錄](ESP32-S3_WiFi_CSI_實作任務與進度紀錄.md)。
