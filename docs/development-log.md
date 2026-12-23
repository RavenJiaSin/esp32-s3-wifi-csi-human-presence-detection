# ESP32-S3 Wi-Fi CSI 實作任務與進度紀錄

更新日期 2026-12-23 ｜ 走動判定已加入 CSI 並在實機運作，監控網頁可校準門檻、拍照與瀏覽相簿，校準後的現場驗證待執行 ｜ T07 已完成初步離線驗證，T09 硬體盤點和移交前五段補錄已完成，接手筆電部署與冒煙測試已通過，T10 板上走動判定、狀態燈與監控網頁已在現有板實測，接手換場地重測（site01）待執行

期末交付為固定房間內的走動觸發錄影。ESP32 偵測到走動後啟動攝影機，將影片存到本機並透過區網通知電腦。現有板已確認無 PSRAM，可繼續用於 CSI 測試。最終錄影板待選定，OV7725 單張拍照已實測，錄影與 microSD 寫入尚待實測。實作順序與驗收條件見[獨立監控實作任務](standalone-monitoring-plan.md)。

## 本輪任務與驗收順序

| ID | 狀態 | 任務 | 操作、驗收與應保留的證據 |
| --- | --- | --- | --- |
| T01 | 已完成 | 盤點目前 Windows 環境 | 確認 PowerShell、Git、Python、pip、目前 Shell 的 ESP-IDF 可用性與 COM 清單。實測結果見下方紀錄。 |
| T02 | 已完成 | 安裝與啟用 ESP-IDF 開發環境 | 以 Espressif 安裝管理器安裝 ESP-IDF v6.1.1 與 ESP32-S3 工具。在新 PowerShell 載入啟用腳本，`idf.py --version` 回傳 `ESP-IDF v6.1.1`，結束碼 `0`。 |
| T03 | 已完成 | 確認板型、USB 與 COM 埠 | 板身標示 `ESP32-S3-DevKitM-1 v1.0` 與 `ESP32-S3-MINI-1 v1.1`，實測晶片為 `ESP32-S3 (QFN56) revision v0.2`。目前使用板上的 ESP32-S3 USB 接孔，透過原生 USB Serial/JTAG 對應 `COM12`，已用拔插驗證。 |
| T04 | 已完成 | 最小編譯、燒錄與開機測試 | ESP-IDF v6.1.1 的官方 `hello_world` 以 `esp32s3` target 編譯成功。經 `COM12` 燒錄，三個映像的寫入雜湊均通過校驗。序列埠紀錄包含兩次完整開機輸出。 |
| T05 | 已完成 | 驗證官方 Router CSI 範例 | ESP-IDF v6.1.1 編譯後經 `COM12` 燒錄，成功連上 2.4 GHz 頻道 6 並取得 DHCP 位址，收到閘道 ICMP Echo Reply。約 8 秒的連續驗收期間收到 872 筆有效 `CSI_DATA`，每筆陣列包含 128 個元素。 |
| T06 | 已完成 | 電腦端存檔與短時間重播 | `COM12` 擷取 60.00 秒原始序列資料。離線驗證取得 6,368 筆有效紀錄（106.13 筆／秒），每筆陣列長 128。最長相鄰有效紀錄間隔為 371.551 ms，發現 1 處序號缺口涵蓋 4 個序號、2 列解析失敗。已產出 CSI 振幅時序圖。 |

**本輪完成點**為 T06。交付一份可重播的 CSI 紀錄、一張振幅時序圖，以及一份封包品質統計。60 秒是冒煙測試的起始長度，正式採集的最低有效封包率與容許中斷時間待量測後訂定。

## 已執行的檢查

| 日期 | 任務 | 結果 | 後續判定 |
| --- | --- | --- | --- |
| 2026-12-15 | T01／工具 | PowerShell 7.7.0、Git 2.56.0.windows.4、Python 3.12.7、pip 25.0.1 可執行。 | 目前 Python 來自 Anaconda；該環境尚未找到 `pyserial`，在 T06 處理。 |
| 2026-12-15 | T01／ESP-IDF | 目前 Shell 找不到 `idf.py`、`esptool`，且 `IDF_PATH` 與 `IDF_TOOLS_PATH` 未設定。開始功能表的程式捷徑中也未找到 ESP-IDF 項目。 | T02 仍需確認是否有自訂位置的 ESP-IDF 安裝，或已有其他可啟用的環境。 |
| 2026-12-15 | T01／序列埠 | Windows 回報 `COM3`、`COM5`、`COM6`、`COM7`、`COM9`、`COM10`。 | 開發板對應的 COM 埠待 T03 以拔插比對。 |
| 2026-12-15 | T02／ESP-IDF | 目前 Shell 找不到 `idf.py`，程序、使用者及系統層級均未設定 `IDF_PATH`、`IDF_TOOLS_PATH` 或 `IDF_PYTHON_ENV_PATH`。已查 `C:\esp`、`C:\Espressif`、`C:\ProgramData\Espressif`、使用者的 `.espressif` 與 `esp` 路徑、專案所在課程目錄，以及桌面和開始功能表捷徑，未找到可啟用的 ESP-IDF。 | `idf.py --version` 尚未取得結果。查核涵蓋常見路徑與上述範圍，自訂安裝位置仍有可能。 |
| 2026-12-15 | T02／Arduino IDE | 已確認 Arduino IDE 安裝於 `%LOCALAPPDATA%\Programs\Arduino IDE`，執行檔的產品版本為 `2.3.11.0`。Arduino 標準資料路徑 `%LOCALAPPDATA%\Arduino15\packages\esp32` 未見 ESP32 板卡套件。 | Arduino IDE 安裝已驗證。T02 需以可執行的 `idf.py --version` 驗收。 |
| 2026-12-15 | T02／安裝與版本驗收 | 以官方 ESP-IDF Installation Manager 0.23.4 安裝 ESP-IDF v6.1.1，安裝目標為 `esp32s3`。SDK 位於 `%LOCALAPPDATA%\Espressif\ESP-IDF\v6.1.1\esp-idf`，啟用後的 `IDF_TOOLS_PATH` 為 `C:\Espressif\tools`。 | 從本工作區在新 PowerShell 執行 `idf.py --version`，實測輸出 `ESP-IDF v6.1.1`，結束碼 `0`。 |
| 2026-12-15 | T03／拔插前基準 | Windows PnP 列出 `COM12`，硬體識別碼 `USB\VID_303A&PID_1001&MI_00`，驅動程式為 `usbser.inf`，狀態為 Started。其他現有 COM 埠使用 Bluetooth 序列驅動程式。 | `303A:1001` 對應 Espressif 原生 USB Serial/JTAG，由多款晶片共用。開發板及模組型號以實體標示確認，COM 埠以拔插結果確認。 |
| 2026-12-15 | T03／USB 拔插驗收 | `16:00:47` 拔線後 `COM12` 與該 Espressif 介面同時消失。`16:00:53` 插回後兩者同時出現。其他 6 個 COM 埠全程未變。 | 確認目前的 USB 線可傳輸資料，板子經晶片內建的 USB Serial/JTAG 連線，Windows 指派 `COM12`。 |
| 2026-12-15 | T03／晶片識別 | 用 ESP-IDF 內附 `esptool` v5.7.0，經 `COM12` 執行 `--no-stub chip-id`。自動偵測為 `ESP32-S3 (QFN56) (revision v0.2)`，結束碼為 `0`。 | 已驗證晶片系列和修訂版。此操作讀取晶片識別並重啟晶片，未寫入快閃記憶體。 |
| 2026-12-15 | T03／屏蔽罩標示 | 使用者提供 `ESPRESSIF`、`ESP32-S3-MINI-1`、`FCC ID: 2AC7Z-ESPS3MINI1`、`IC: 21098-ESPS3MINI1`、`CMIIT ID: 2022DP6085`、`MCN8`。 | 確認為 Espressif `ESP32-S3-MINI-1` 模組，採模組上的 PCB 天線。`MCN8` 依實體字樣記錄。 |
| 2026-12-15 | T03／板型與版本驗收 | 使用者補充板身標示 `ESP32-S3-DevKitM-1 v1.0` 與 `ESP32-S3-MINI-1 v1.1`。 | 板型及版本已記錄。依官方板卡接孔說明與 Windows 拔插結果，`COM12` 對應本次使用的 ESP32-S3 USB 接孔。 |
| 2026-12-15 | T04／編譯 | 執行 `idf.py set-target esp32s3` 和 `idf.py build`。使用官方範例原始碼，設定 8 MB Flash 與原生 USB Serial/JTAG 主控台。 | 產出 `build/hello_world.bin`，150,400 bytes。編譯紀錄為 `build.log`。 |
| 2026-12-15 | T04／燒錄 | 執行 `idf.py -p COM12 flash`。`esptool` 辨識晶片為 ESP32-S3 rev v0.2，USB 模式為 USB-Serial/JTAG，Flash 容量為 8 MB。 | Bootloader、分割表及應用程式各自通過雜湊校驗，燒錄結束碼為 `0`。紀錄為 `flash.log`。 |
| 2026-12-15 | T04／開機驗收 | 以 Python 序列埠讀取 `COM12`，擷取到兩次 `Hello world!` 和兩次晶片資訊。範例序列輸出為 `This is esp32s3 chip with 2 CPU core(s), WiFi/BLE, silicon revision v0.2, 8MB external flash`。 | 已驗證應用程式在自動重啟後再次執行。紀錄為 `boot.log`。本輪停在 T04。 |
| 2026-12-15 | T05／官方範例預編譯 | `esp-csi` commit `8633d67152db2808f141cc1595970aa9cf406045`，ESP-IDF v6.1.1，target `esp32s3`。測試副本設定原生 USB Serial/JTAG 主控台及 8 MB Flash，加入首筆閘道 ICMP 回包日誌。 | `esp_csi_gain_ctrl` 0.1.5 缺少 ESP-IDF 6.1 的 ESP32-S3 預編譯庫。測試副本停用該增益補償並通過預編譯，CSI 陣列保留驅動程式提供的數值。 |
| 2026-12-15 | T05／編譯與燒錄 | 套用更正後的本機 Wi-Fi 設定，執行 `idf.py build` 與 `idf.py -p COM12 flash`。 | 編譯與燒錄結束碼均為 `0`，重啟後序列埠確認 `csi_recv_router` 開機。 |
| 2026-12-15 | T05／Wi-Fi 與閘道驗收 | 裝置取得 DHCP IPv4 位址與預設閘道，CSI 回報 2.4 GHz 頻道 6。韌體的 Ping 成功回呼印出 `T05: gateway ICMP echo reply received`。 | 確認開發板本身收到閘道的 ICMP Echo Reply。 |
| 2026-12-15 | T05／CSI 輸出驗收 | 自第一筆有效資料起，第 0 至 8 秒各有有效 `CSI_DATA`，共 872 筆，每筆均含 128 個數值且與 `len` 欄位相符。 | `verify-t05.json` 保存驗收統計，`sample-t05.csv` 保存含標頭的 3 筆完整陣列樣本，AP MAC 已遮蔽。T06 尚未開始。 |
| 2026-12-15 | T06／原始擷取 | 16:35:53 起以 `COM12` 接收 60.00 秒，保留 2,848,252 bytes 未改寫的序列內容。擷取沿用 T05 韌體及 2.4 GHz 頻道 6，未套用選用的增益補償。 | 原始檔和擷取 metadata 保存在 `%LOCALAPPDATA%\Espressif\projects\T06-capture`。離線重播已核對 SHA-256 與檔案大小。 |
| 2026-12-15 | T06／離線驗收 | 完整的 CSI 候選列共 6,370 列，6,368 列通過 CSV 欄位、I/Q 陣列、符號範圍與 `len` 檢查，解析成功率 99.97%，有效封包率 106.13 筆／秒。 | 兩列欄位數異常，另有 1 個未換行的結尾片段，單獨列計。圖表使用 6,368 筆同格式封包，繪製 3 組 I/Q 的振幅。 |
| 2026-12-15 | T06／時序與序號 | 以 ESP32-S3 封包的 `local_timestamp` 計算相鄰有效紀錄間隔，最大為 371.551 ms（序號 `35429` → `35430`）。有效序號在 `36659` → `36664` 缺 4 個，包含一筆已辨認到序號的解析錯誤列。 | 缺口是範例輸出的 `id` 未出現在有效紀錄中的數量。解析錯誤列與序號缺口採不同口徑，兩者可能重疊。 |
| 2026-12-15 | 錄製 CLI | 新增 `setup`、`record` 及本機 TOML 設定。以板上 T05 韌體實測 `COM12`，倒數後錄製 2.03 秒，離線重播得到 227 筆有效 CSI。 | 韌體編譯通過，錄製測試沿用板上的 T05 韌體。另驗證中斷與序列埠錯誤時會保留錄製資訊。 |
| 2026-12-15 | README 首次部署複驗 | 用乾淨專案副本建立本機設定，沿用已安裝的 ESP-IDF v6.1.1。`setup` 重新取得範例、編譯並燒錄至 `COM12`。以 `record` 倒數 10 秒後錄製 60.00 秒，再用新建的 Python 3.12 `.venv` 重播與繪圖。 | 2,433 筆有效 CSI，每筆 128 個數值，解析失敗與序號缺口皆為 0。平均 40.55 筆／秒，最長相鄰有效封包間隔 3.197 秒。README 補上獨立分析環境與資料品質檢查。 |
| 2026-12-15 | README 複驗／連線品質 | 補充測試確認板子透過 DHCP 取得位址，收到預設閘道的 ICMP Echo Reply，CSI 來自 2.4 GHz 頻道 6。前 9 個秒區間中，第 2 秒未收到有效 CSI。 | 本次 60 秒錄製也有 9 個裝置時間秒區間無有效 CSI。本輪完成部署與錄製流程驗證，採集品質結果另列於重播統計。 |

README 首次部署的重播與閘道測試結果見[驗證摘要](../validation/readme-smoke/summary.json)。

T04 的測試專案、編譯產物與日誌保存在 `%LOCALAPPDATA%\Espressif\projects\T04-hello-world`，使用純 ASCII 路徑供 Windows 工具鏈編譯。

T05 的測試副本、編譯產物和驗收證據保存在 `%LOCALAPPDATA%\Espressif\projects\T05-router-csi\csi_recv_router`。Wi-Fi SSID 與密碼保存在本機設定與建置產物中，分享時使用已遮蔽的驗收樣本與統計。

T06 交付 [離線統計](../validation/t06/csi-replay-summary.json)、[振幅時序圖](../validation/t06/csi-amplitude.png)與[重播程式](../analysis/replay_csi.py)。原始序列檔仍保留來源 AP 的硬體位址。從專案根目錄重播時執行下列命令，無須開啟 COM 埠。圖中的 8、20、44 是從 0 起算的 I/Q 配對位置，振幅為 `sqrt(I² + Q²)`。

```powershell
$capturePath = Join-Path $env:LOCALAPPDATA 'Espressif\projects\T06-capture'
python -m analysis.replay_csi (Join-Path $capturePath 'csi-serial-20261215.log') (Join-Path $capturePath 'capture-20261215.json') .\replay-results\t06
```

每次測試追加一列，填入日期、任務 ID、實際版本或設定、結果與證據路徑。若失敗，保留第一個錯誤及重試結果，例如「可編譯但無法開啟 COM 埠」，讓下一次直接從失敗點接續。

### T02 PowerShell 啟用方式

可使用桌面的 `IDF_v6.1.1_Powershell` 捷徑，或在新的 PowerShell 執行以下已驗證的命令。`PYTHONUTF8` 僅套用到目前終端機，設定後從含中文的工作區執行版本命令已通過，且首次驗證出現的 Unicode 提示已消失。

```powershell
$env:PYTHONUTF8 = '1'
. "$env:LOCALAPPDATA\Espressif\activate-esp-idf-v6.1.1.ps1\Microsoft.v6.1.1.PowerShell_profile.ps1"
idf.py --version
```

## 2026-12-16｜T07 初步分析

使用 `empty`、`still_02`、`move_02` 各一段約 60 秒的錄製。三段來自同一 AP、頻道 3，原始檔與配對 JSON 的大小及 SHA-256 核對一致。解析失敗與序號缺口均為 0。

採用共同的主要封包格式，選出 51 組 I/Q 振幅。以各配對在三段合併資料中的振幅中位數正規化，計算 2 秒視窗內的絕對中位差（MAD），再取各配對的 MAD 中位數。相鄰封包或封包到視窗邊界的間隔超過 250 ms 時，排除該視窗。250 ms 是本次分析用的視窗篩選值。

| 情境 | 有效封包 | 保留視窗 | 正規化 MAD 中位數（四分位範圍） | 最長封包間隔 |
| --- | ---: | ---: | ---: | ---: |
| `empty` | 6,010 | 23 / 29 | 3.57%（3.44–3.78%） | 1,011.744 ms |
| `still_02` | 5,923 | 14 / 29 | 3.89%（3.66–4.17%） | 1,021.643 ms |
| `move_02` | 6,076 | 11 / 29 | 4.97%（4.53–5.64%） | 1,015.811 ms |

走動段的振幅波動最高，無人與靜止段的波動分布有重疊。靜止段相對無人段的各配對振幅中位數，絕對差異的中位數為 6.32%（以各配對的合併中位數為尺度）。目前每種情境各一場，待以三輪獨立採集檢查這項差異能否重現。`still_01` 的檔名與 JSON 標籤不同，本次分析只採用上述三段。

下一節記錄原三輪的實際錄製順序。目前的走動錄製步驟見 [T07 走動採集指引](t07-collection.md)。

## 2026-12-16｜T07 三輪採集結果

`r01` 至 `r03` 共九段，比對原始檔與 JSON 的檔案大小及 SHA-256 均一致，皆標記為完成。這批使用同一 AP、頻道 9，與初步分析的頻道 3 分開解讀。有效封包率約每秒 100 筆，解析錯誤及序號缺口均為 0。只有 `r01-empty` 有超過 500 ms 的間隔，共 3 次，最長 1.012 秒。依紀錄時間，三輪的實際順序都是無人、靜止、走動，情境與順序效應仍待輪換採集釐清。資料夾目前未見過渡段紀錄，本次依封包間隔篩選視窗。

沿用初步分析的 51 組 I/Q、2 秒視窗和 250 ms 間隔篩選，以本批合併振幅中位數正規化。共保留 258 個視窗，`r01-empty` 保留 26 個，其餘各段均保留 29 個。

| 輪次 | 無人波動 | 靜止波動 | 走動波動 | 靜止減無人 |
| --- | ---: | ---: | ---: | ---: |
| r01 | 4.99% | 4.42% | 5.35% | −0.56 個百分點 |
| r02 | 4.91% | 4.12% | 5.11% | −0.80 個百分點 |
| r03 | 3.89% | 4.68% | 4.73% | +0.79 個百分點 |

波動值是保留視窗的正規化 MAD 中位數。靜止與無人的 I/Q 振幅中位數剖面差異依輪次為 0.60%、4.63% 與 11.56%，無人場次互相比較也相差 1.90% 至 7.16%。`r02` 和 `r03` 的靜止相對無人差異在兩輪皆非零的配對中，方向一致者約 2%。三輪均觀察到走動波動最高，靜止與無人的差異方向仍待複驗。下次優先輪換採集順序並補記各段過渡時間，再用同一方法檢查是否跨輪重現。

## 2026-12-16｜T07 RSSI 與 CSI 特徵跨輪比較

沿用上述九段資料和同一主要封包格式，離線近似 WiFi Motion RSSI 的取樣與特徵計算。RSSI 每 100 ms 取該區間最後一筆封包的值，對每 20 筆計算相鄰絕對差值的平均。CSI 對格式相容的相鄰封包計算 `1 − 正規化複數相關的幅值`，取每 100 ms 的距離峰值。每個完整 2 秒視窗記錄峰值的中位數，以及相鄰峰值絕對差值的平均。分析只保留 20 個區間都有資料的視窗。這裡的 RSSI 取自逐封包紀錄，原韌體則定期查詢 AP 資訊。 [參考專案的偵測流程](https://github.com/soyunomas/esp32-projects/tree/main/WiFi-Motion-RSSI-ESP32-S3#detection-pipeline)

| 輪次 | RSSI 相鄰差值平均（dB） | CSI 距離峰值（×10⁻³） | CSI 峰值相鄰差值平均（×10⁻³） |
| --- | ---: | ---: | ---: |
| r01 | 0.105／0.368／0.526 | 2.951／2.458／3.735 | 3.917／1.233／2.504 |
| r02 | 0.000／0.000／0.579 | 2.898／3.268／3.594 | 2.568／3.485／2.871 |
| r03 | 0.211／0.000／0.579 | 2.635／3.529／3.386 | 1.924／2.241／2.355 |

各格依序為無人、靜止、走動三段的視窗中位數。`r01-empty` 保留 25 個視窗，其餘各段均保留 29 個。以兩輪的場次中位數設定空房與靜止的門檻及高低方向，再測留出的一輪，得到下列視窗平衡準確率。視窗同屬原始錄製，場次數仍為每輪每情境一段。

| 特徵 | 留出 r01 | 留出 r02 | 留出 r03 |
| --- | ---: | ---: | ---: |
| RSSI 相鄰差值平均 | 38.0% | 58.6% | 24.1% |
| CSI 距離峰值 | 26.0% | 56.9% | 17.2% |
| CSI 峰值相鄰差值平均 | 24.1% | 46.6% | 46.6% |

RSSI 相鄰變化三輪都是走動最大。空房與靜止的高低方向隨輪次變化，留輪測試也未呈現穩定的區分能力。三輪實際順序相同，因此複驗將輪換空房與靜止的順序，並量化兩者與當輪空房基準的 CSI 振幅剖面差異。操作與判讀方式見 [T07 靜止複驗](t07-still-validation.md)。完整統計與圖表位於本機 `replay-results/t07-rssi-csi-features/`。

## 2026-12-18｜T07 改以走動偵測為目標

專案改為判定房間內是否出現走動。空房錄製作為對照，既有靜坐段只用於觀察走動誤報。早先的[靜止複驗](t07-still-validation.md)保留為研究紀錄。

以原三輪的空房及走動錄製重算 RSSI 相鄰絕對差值平均。依設備時間從第一筆起切完整且互不重疊的 2 秒視窗，每 100 ms 取主要封包格式中最後一筆 RSSI，剔除有缺值的視窗，每段取其餘視窗的中位數。每次留出一輪，用另外兩輪的空房場次中位數與走動場次中位數取中點為門檻，分數達門檻即判為走動。

| 留出輪次 | 門檻（dB） | 空房段中位數（dB） | 走動段中位數（dB） | 空房／走動判定 | 靜坐段誤報 |
| --- | ---: | ---: | ---: | --- | --- |
| r01 | 0.342 | 0.105 | 0.526 | 兩段皆正確 | 有 |
| r02 | 0.355 | 0.000 | 0.579 | 兩段皆正確 | 無 |
| r03 | 0.303 | 0.211 | 0.579 | 兩段皆正確 | 無 |

以錄製段判定，走動命中 3/3，空房誤報 0/3。若每 2 秒獨立判定，空房有 12/83 個視窗會觸發，走動有 81/87 個視窗會觸發。同一段內的視窗彼此相關，以上是離線基準。三輪都在相同配置下先錄空房再錄走動，正式採集要輪換順序並使用獨立時段。靜坐段有一次誤報，正式驗證應納入日常未走動情境，確認誤報率。

## 2026-12-18｜T09 硬體盤點

### 板型與 PSRAM 實測

現有板為 `ESP32-S3-DevKitM-1 v1.0`，模組標示 `ESP32-S3-MINI-1 v1.1`。使用板上的原生 USB Serial/JTAG，從 `COM12` 以 Espressif 工具 v5.7.0 讀取 Flash 和晶片 eFuse。兩項命令均為唯讀，板上韌體無須重燒。

| 檢查 | 實測結果 |
| --- | --- |
| `esptool --chip esp32s3 --port COM12 --no-stub flash-id` | ESP32-S3 QFN56 rev v0.2，晶片內建 8 MB Flash，Flash ID 讀到 8 MB、Quad SPI。 |
| `espefuse --chip esp32s3 --port COM12 summary FLASH_CAP PSRAM_CAP PSRAM_CAP_3 PSRAM_VENDOR` | `FLASH_CAP = 8M`，`PSRAM_CAP = None`，`PSRAM_CAP_3 = False`，`PSRAM_VENDOR = None`。 |

實測結果符合 **ESP32-S3-MINI-1-N8，8 MB Flash、無 PSRAM**。同系列的 `-N4R2` 則為 4 MB Flash、2 MB PSRAM。 [Espressif 模組資料表](https://documentation.espressif.com/esp32-s3-mini-1_mini-1u_datasheet_en.pdf#page=3)

讀取 eFuse 後將板子重啟回原有韌體，確認 `COM12` 在 10 秒內輸出 681 列 `CSI_DATA`。

### 相機與 microSD 腳位

參考 J1、J3 排針，優先使用 GPIO1、2、4–18、21。此版本也可評估 J3 的 GPIO33–38、47。GPIO39–42 與外部 JTAG 訊號共用。預留 GPIO19/20 給原生 USB、GPIO43/44 給板載 USB-to-UART、GPIO48 給板載 RGB LED。避開開機綁定腳 GPIO0、3、45、46，以及與記憶體介面有關的 GPIO26。 [DevKitM-1 排針表](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitm-1/user_guide.html#header-block) [ESP32-S3 GPIO 指南](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/gpio.html)

以常見 8-bit DVP JPEG 相機模組及 SPI microSD 模組為假設，下列配置可同時分配 18 個互不重疊的 GPIO，並保留兩個選用相機控制腳。

| 周邊 | 訊號 | DevKitM-1 GPIO |
| --- | --- | --- |
| 相機 DVP | D0–D7（依序） | 4、5、6、7、8、9、14、15 |
| 相機時序 | XCLK、PCLK、VSYNC、HREF（依序） | 16、17、18、21 |
| 相機 SCCB | SDA、SCL | 1、2 |
| 相機選用控制 | PWDN、RESET | 38、47（若模組有引出並需要控制） |
| microSD SPI2 | CS、MOSI、SCLK、MISO（依序） | 10、11、12、13 |

2026-12-23 已用 OV7725 模組照此表接線並成功取像，見[相機拍照與相簿](#2026-12-23相機拍照與相簿)。以下為盤點當時的紀錄。

這次完成的是排針與介面相容性盤點。現場相機及讀卡模組的完整型號、電壓和接頭腳序尚未確認，兩者尚未實際接線、取像或寫卡。接線前須核對模組供電、訊號電位及共地，並用實體模組驗證相機首幀和 SD 寫入。 [相機驅動腳位定義](https://github.com/espressif/esp32-camera/blob/master/driver/include/esp_camera.h) [ESP32-S3 SPI2 腳位](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/spi_master.html#gpio-matrix-and-io-mux)

### 換板建議

現有 DevKitM-1 可繼續作為 CSI 測試板。若手上已有適用的 JPEG 相機及 SPI 讀卡模組，現有板也可嘗試 CIF 或更低解析度的單張 JPEG 概念驗證。最終單板錄影原型**建議換成含 PSRAM、攝影機與 microSD 卡槽的 ESP32-S3 板**，例如 ESP32-S3-EYE v2.2（8 MB PSRAM、OV2640、microSD）。主要限制是現有板的影像緩衝空間。官方相機驅動在高於 CIF 的 JPEG 設定下需要 PSRAM，整合錄影效能仍以實測為準。 [Espressif 相機驅動說明](https://github.com/espressif/esp32-camera#important-to-remember) [ESP32-S3-EYE 板卡規格](https://docs.espressif.com/projects/esp-board-manager/en/latest/references/boards/esp32_s3_eye.html)

## 2026-12-21｜T10 板上走動判定與監控網頁

T08 的門檻尚未定案，觸發要接的硬體也未決定，因此這一步先完成判定和觸發的框架。門檻沿用通用值 0.4 dB，觸發先用一支 GPIO，兩者之後都能從網頁或設定修改。

**判定核心。** `firmware/walk-monitor/components/walk_core/` 是不依賴 ESP-IDF 的純 C 程式，用電腦的 gcc 測試。它照搬 `analysis/walk_detection.py` 的規則，包括裝置時鐘、`id` 回退與時間戳回繞的處理、前 100 個封包鎖定主要格式，以及分數為 19 次相鄰差值總和除以 19 的倍精度值。因此 C 與 Python 的分數逐位相同。`tests/test_walk_core.py` 用三種輸入逐窗比對兩邊的視窗起點、取樣數、分數與判定：

- 含抖動、斷流、混合格式、時間戳回繞、重複序號與壞行的合成資料；
- 門檻 0.25 dB 的同一份資料；
- `captures/` 內的兩份實錄（demo-01 的 14 個視窗、handoff-dst-smoke 的 29 個視窗）。

刻意讓 C 端改用 0.3 dB 時，走動視窗數與 Python 不同（3 對 4、18 對 22），確認比對能抓到差異。

**實機結果（現有 DevKitM-1，COM3，`setup-monitor` 燒錄）。**

| 項目 | 結果 |
| --- | --- |
| 開機到取得 IP | 約 3.8 秒，channel 3，AP RSSI −26 dBm |
| 封包率 | 網頁開著每秒平均 113 個，關閉時 104 個，佇列丟棄 0 |
| 走動事件 | 開機 8 秒出現 `walk_started`，之後的 `walk_stopped` 記錄持續 20 秒。API 回報的 GPIO33 狀態隨事件切換；燈號顏色與實際走動起訖未逐一對照 |
| 網頁與 API | `/`、`/api/status` 正常。`csi-walk.local` 在接手筆電上時好時壞：PowerShell `Invoke-WebRequest` 曾成功，`curl`、`Resolve-DnsName` 與 2026-12-22 的重試逾時，直接用 IP 一律正常。設定寫入後重開機仍保留；超出範圍或非數字的設定回 400 且不寫入 |
| 既有工具 | USB 的 `CSI_DATA` 可直接給 `detect`、`record` 使用，10 秒錄製可正常重播與判定 |

韌體約 0.9 MB，預設的 1 MB 應用分割區只剩 11%，所以 `sdkconfig.defaults` 改用 single app large 分割表（1.5 MB，剩 40%），保留空間給之後的觸發硬體。尚未驗證的項目：拔掉 USB 只接電源時的長時間運作、Wi-Fi 斷線後自動重連，以及 GPIO33 實際接上負載。

## 2026-12-22｜接手筆電環境與走動監控交接

**接手筆電已能編譯、燒錄、錄製與跑完整測試，板上走動監控韌體可在家用路由器下運作。** 這一節整理換電腦時要對照的環境差異、已驗證的結果，以及還沒做的檢查。原筆電的設定見[手動部署與排查](deployment.md)，兩台的路徑與 COM 埠不同。

### 接手筆電環境

| 項目 | 本機實測（2026-12-22 重新核對） |
| --- | --- |
| 開發板連線 | 板上的 ESP32-S3 USB Port，原生 USB Serial/JTAG，對應 `COM3`（`USB\VID_303A&PID_1001&MI_00`）。另一個 UART 接孔的 CP2102N 驅動未安裝（裝置管理員錯誤碼 28），而且韌體主控台走 USB Serial/JTAG，UART 接孔收不到 `CSI_DATA`。 |
| ESP-IDF | v6.1.1，以 winget 安裝的 EIM CLI 0.23.4 建置。SDK 在 `C:\esp\v6.1.1\esp-idf`，工具在 `C:\Espressif\tools`，安裝設定移到 `C:\Espressif\eim_config.toml`。 |
| 啟用腳本 | `C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1`。與原筆電的 `%LOCALAPPDATA%\Espressif\activate-esp-idf-v6.1.1.ps1\…` 不同。 |
| 擷取與燒錄 Python | ESP-IDF 內附 Python 3.11.15（`$idfPython`），含 `pyserial`，沒有 Matplotlib。 |
| 分析 Python | 專案 `.venv`：Python 3.12.10、NumPy 1.26.4、Matplotlib 3.9.2、pyserial 3.5。`analysis.replay_csi` 要畫圖，需用 `.venv` 執行。 |
| C 核心測試 | MSYS2 gcc 13.3.0，`C:\msys64\usr\bin\gcc.exe`。`tests/test_walk_core.py` 會自動找到它。 |
| 終端機 | Windows PowerShell 5.1、Git 2.53.0。 |

每開一個新的 PowerShell 都先執行下列命令。漏掉最後一行時，`& $idfPython …` 會出現「管線元素中 '&' 後面的運算式產生的物件無效」。

```powershell
. 'C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1'
$env:PYTHONUTF8 = '1'
$idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
idf.py --version
```

`config.toml` 只放在本機，不進版控，交接時也不傳。接手時注意三點：

- `[serial]` 的 `port` 填本機實際 COM 埠，這台是 `COM3`。
- `[wifi]` 只能有一組 `ssid`、`password`。重複的鍵會讓 `setup`、`setup-monitor` 停在「Cannot overwrite a value (at line N, column M)」。
- 只能用 2.4 GHz WPA2-Personal。iPhone 熱點要開「最大化相容性」才會是 2.4 GHz WPA2；若 Windows 先前存過同名的 WPA3 設定檔，需先 `netsh wlan delete profile name="熱點名稱"` 再重新連線。

驗證程式碼的命令如下，從專案根目錄執行。2026-12-22 共 27 個測試通過。

```powershell
& $idfPython -m unittest tests.test_walk_core tests.test_walk_detection tests.test_deploy_monitor
```

### 接手冒煙測試

依[組員接手後重測](#組員接手後重測)第 1、2 步，2026-12-18 在接手筆電經 `COM3` 錄 60 秒的 `handoff-dst-smoke`，存在 `.\captures\handoff\receiver-smoke`。2026-12-22 用 `.venv` 重播核對結果如下。

| 項目 | 結果 |
| --- | --- |
| 擷取狀態 | `complete`，60.00 秒，2,543,416 bytes，雜湊與 JSON 相符 |
| 有效筆數 | 6,033 筆，100.55 筆／秒，CSI 陣列長度均為 128，頻道 3 |
| 解析失敗與序號 | 解析失敗 0，序號缺口 0，末尾 1 個錄製停止時的不完整行 |
| 最長封包間隔 | 1030.227 ms，與原場地五段補錄的約 1 秒一致 |

本機沒有 USB 交付的 `handoff-src-pass` 原始檔，第 2 步中「重播來源檔並核對 8 組起訖」待取得交付包後補做。第 3 步 `receiver-site01` 四段尚未錄製。

### 板上監控韌體：網路與網頁

板子目前連家用路由器，頻道 3，DHCP 取得 `192.168.0.31`，AP RSSI 約 −20 至 −29 dBm，封包率約每秒 101 個。網頁與 API 由 ESP32 自己提供，`csi-walk.local` 是板子用 mDNS 廣播的名稱。這台 Windows 上 mDNS 解析常逾時，用 IP 開 `http://192.168.0.31/` 一律正常。IP 由路由器分配，換網路或租約到期可能改變，長期使用建議在路由器設定保留位址。

`recording/web_load_test.py` 用來檢查網頁輪詢會不會干擾感測。它依序跑四個各 120 秒的階段：無 HTTP、1 個每秒輪詢的瀏覽器、5 個同時輪詢、再無 HTTP，同時從 USB 讀 `CSI_DATA` 逐窗判定。結果寫到 `captures/web-load-<時間>/`（不進版控）。執行前房間保持無人，`--delay` 預設 60 秒讓人離開。

```powershell
& $idfPython -m recording.web_load_test --host 192.168.0.31
```

2026-12-21 在手機熱點（iPhone，172.20.10.x 網段，頻道 6）下的結果：

| 階段 | 輪詢數 | CSI／秒 | 走動視窗／完整視窗 | 分數中位數（dB） | HTTP 成功／失敗 |
| --- | ---: | ---: | ---: | ---: | ---: |
| A1 | 0 | 102.6 | 35／57 | 0.84 | — |
| B | 1 | 109.8 | 42／58 | 0.82 | 121／0 |
| C | 5 | 142.9 | 38／54 | 0.79 | 599／2 |
| A2 | 0 | 103.1 | 51／52 | 1.26 | — |

佇列丟棄均為 0。輪詢讓封包率上升，但分數沒有跟著變高，前後兩段無 HTTP 的 A1、A2 反而差最多，**看不出網頁會干擾判定**。**手機熱點不適合 RSSI 走動判定。**無人時 61%–98% 的視窗仍被判為走動：熱點回報的 RSSI 以 2 dB 為一階在 −24、−26、−28、−29 之間跳動，常見的空房分數 1.263 dB 正好是 19 步中有 12 步跳 2 dB，遠高於 0.4 dB 門檻。這是發送端功率在變，不是人體造成的。家用路由器下的同樣測試未執行。若之後必須用熱點，可研究用 CSI 子載波形狀做正規化、抵消發送端功率變化，目前未實作。

### 板上狀態燈

GPIO48 的 RGB 燈改成「閃爍＝還沒準備好或有問題，恆亮＝正常運作」。規則在 `walk_core` 的 `walk_led_for()`，有 7 個主機端單元測試；`outputs.c` 依開機時間決定閃爍相位，`monitor.c` 的佇列等待從 200 ms 縮短為 50 ms，沒有封包時燈號仍能準時閃爍。

| 燈號 | 狀態 |
| --- | --- |
| 藍色慢閃（0.5 秒亮／暗） | 開機正在連 Wi-Fi，或斷線後重連中 |
| 白色慢閃 | 已連上 Wi-Fi，等待第一個判定視窗 |
| 綠色恆亮 | 正常運作，沒有人走動 |
| 紅色恆亮 | 有人走動。Wi-Fi 斷線時仍維持到走動結束，與 GPIO33 一致 |
| 黃色快閃（0.2 秒亮／暗） | 已連上 Wi-Fi，但收不到可用封包（感測中斷） |

2026-12-22 以 `setup-monitor` 燒錄，編譯無新警告。重開後 `/api/status` 回報已連線、走動中（旁邊有人）。燈號尚未逐項目視確認：按 RST 應看到藍色慢閃 → 白色慢閃 → 綠或紅；關掉路由器應先黃色快閃、再轉藍色慢閃。

### 交接狀態與下一步

分支 `feature/walk-monitor` 比 `main` 多三個 commit，都還沒推送：

| Commit | 內容 |
| --- | --- |
| `d94edf4` | 錄製檔與即時序列輸入的 RSSI 走動判定（`analysis/walk_detection.py`、`detect`） |
| `4a99c65` | 板上獨立判定韌體 `firmware/walk-monitor`：GPIO33 觸發、RGB 燈、區網監控網頁 |
| `01739f7` | 網頁負載對感測影響的測試 `recording/web_load_test.py` |

狀態燈改版與本節文件與上述 commit 分開提交。`feature/walk-detector` 停在 `d94edf4`，內容已包含在本分支。

尚未驗證：

- 狀態燈各模式的目視確認。
- 只接 USB 電源、不接電腦的長時間運作，以及斷電後自動恢復。
- Wi-Fi 斷線後自動重連，以及期間的燈號與 GPIO33。
- GPIO33 實際接上負載。要接的硬體還沒決定。
- 家用路由器下的網頁負載測試。

接手後建議的順序：

1. 依上方命令啟用環境、填好 `config.toml`，跑 27 個測試。
2. 目視確認狀態燈，再拔掉電腦只接電源，觀察燈號與網頁狀態。
3. 依[組員接手後重測](#組員接手後重測)第 3 步錄 `receiver-site01` 四段，用 `detect` 檢查 0.4 dB 通用門檻在新場地的漏報與誤報。
4. 確認要觸發的硬體後，再決定 GPIO33 的接法與 T11–T15 的順序。

## 2026-12-23｜走動判定加入 CSI

走動判定改為每個 2 秒視窗同時計算 RSSI 和 CSI 分數，電腦端、板上韌體與監控網頁都已加入。**CSI 門檻是暫定值，要依場地校準。**

**CSI 分數。** 沿用 [T07 特徵比較](#2026-12-16t07-rssi-與-csi-特徵跨輪比較)的「CSI 距離峰值」：同一主要格式的相鄰封包計算 `1 − 正規化複數相關的幅值`，每 100 ms 取最大值，再取視窗內的中位數。只用前 128 個數值（LLTF），略過硬體可能標為無效的前 4 個。整體功率與共同相位改變時距離為 0。CSI 全為 0 的封包不計。

**合併方式。** `both`（預設）兩者都達門檻，`either` 任一達門檻，`rssi` 為原本的方法。

**門檻依據。** 0.0032 由 T07 三輪的各段中位數推估，原始檔不在這次開發的電腦上，沒有逐視窗驗證：

| CSI 距離峰值中位數（×10⁻³） | 無人 | 靜止 | 走動 |
| --- | ---: | ---: | ---: |
| r01 | 2.951 | 2.458 | 3.735 |
| r02 | 2.898 | 3.268 | 3.594 |
| r03 | 2.635 | 3.529 | 3.386 |

走動與無人分得開，靜止與走動重疊，所以 CSI 不能單獨使用。以 0.4 dB 判定時，只用 RSSI 就能讓這 9 段全對，**這些數字還不能證明加入 CSI 會更準**。

**已驗證。** C 核心與 Python 在三種模式下，以合成資料逐窗比對分數與判定完全一致。`monitor.c`、`settings.c`、`web.c` 以假的 ESP-IDF 標頭在電腦上編譯執行，確認設定的儲存、讀回與範圍檢查，以及狀態 JSON 最長 9,619 bytes，小於 12,288 bytes 的緩衝區。網頁以模擬資料在桌面與手機寬度檢查：RSSI、CSI 各一張分數圖，深色代表該訊號達門檻，下方色帶是最後判定，三者時間對齊。佇列由 256 筆改為 128 筆，因為每筆要多帶 128 bytes 的 CSI。

**待完成。**

1. 用 T07 九段與移交五段逐視窗比較 `rssi` 與 `both`，校準 CSI 門檻。特別檢查 `handoff-src-pass` 的 8 次短暫經過有沒有漏掉。
2. 若 `both` 沒有減少誤報或漏掉短暫經過，預設改回 `rssi`。

### 實機燒錄

在另一台 Windows 電腦以 EIM 0.23.4 安裝 ESP-IDF v6.1.1（`C:\esp\v6.1.1\esp-idf`），啟用腳本為 `C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1`，板子在 `COM4`。`setup-monitor` 編譯燒錄成功，含校準網頁的映像為 0xe9420 bytes，應用程式分割區剩 38%。

- 開機約 4 秒取得 IP，載入 `both`、0.4 dB、0.0032。
- 從 USB 讀 40 秒，收到 4,110 筆 `CSI_DATA`，約每秒 100 筆。電腦端算出 20 個完整視窗，RSSI 達標 7 個，CSI 達標 2 個，兩者都達標 1 個。當時房間內的活動沒有記錄，不能用來評估準確率。
- 加入校準網頁後再讀 40 秒，20 個視窗中 1 個判為走動。板子記錄 26.0 秒開始、32.0 秒停止走動，與電腦端用同一份 USB 資料算出的結果一致。
- 某次開機連上 Wi-Fi 後第 3–7 秒，封包在 −17 與 −22 dBm 兩個固定狀態間來回跳，約每 0.3 秒切換，兩個狀態的 CSI 也不同（距離 0.87–0.98）。RSSI 和 CSI 因此同時超過門檻，板子誤記一次開始走動。規律的兩段切換像是路由器切換發射天線，原因未證實。前後兩次各 40 秒的錄製中沒有出現。
- `config.toml` 填到 5 GHz 網路時，序列埠會持續顯示 `disconnected (reason 201)`，代表找不到該名稱的 2.4 GHz 網路。

### 網頁校準流程

監控網頁新增「校準」區塊，操作見 [README](../README.md#校準門檻)。計算全部在瀏覽器進行，韌體的 C 程式不變。

- **分段。** 以板子的視窗時間計時，按下開始後至少 15 秒才開始收，固定收 30 個視窗。板子保留最近 60 個視窗，手機短暫鎖定後仍能補回。完整視窗少於 20 個，或板子中途重開機，該步驟要重錄。
- **選門檻。** 對三種判定方式，在相鄰分數的中點中找「漏掉走動比例」與「誤報比例」平均最低的門檻。同分時先選兩個訊號單獨判定也最準的一組，再選離判對的視窗最遠的一組，避免其中一個門檻低到沒有作用。三種方式同分時依序選 `both`、`rssi`、`either`。
- **不給建議。** 最佳結果的平均錯誤仍超過 20% 時，判為分不出來。
- **限制。** 門檻與錯誤數出自同一份資料，數字會偏樂觀，所以另有只驗證、不改門檻的一輪。以常態雜訊模擬 200 次，校準當下平均錯誤 4.0%，換一批新資料為 8.5%，通用預設值為 12.9%。這是合成資料，只用來確認方法，不代表現場準確率。
- **只分兩種狀況。** 校準原本錄空房、靜坐、走動三步，2026-12-23 改為「沒人走動」和「有人走動」兩步，專案只判斷有沒有人走動。有人在場但不走動屬於「沒人走動」；校準時若離開房間錄這一步，坐著的人造成的誤報就不會反映在結果中。

已用模擬板子走完校準、套用、改回、驗證、取消、感測中斷和分不出來的情況。**尚未用現場的真實走動資料校準。**

## 2026-12-23｜相機拍照與相簿

手上的模組是 OV7725，不使用 microSD。走動監控加入自動拍照、網頁拍照按鈕、內建 Flash 儲存與相簿，操作見 [README](../README.md#拍照與相簿)。

**相機。** 晶片編號 `0x77 / 0x21`。OV7725 沒有 JPEG 輸出，現有板也沒有 PSRAM，所以取 320×240 灰階（76,800 bytes），再由板子壓成 JPEG。官方驅動以 repeated start 讀暫存器時一律得到 `0xFE`，改成先送 stop 再讀才正常，因此用連結器的 `--wrap=SCCB_Read` 換掉讀取函式。

**儲存。** 新增 `partitions.csv`，應用程式 1.5 MB，照片分割區 6.4 MB，每格 16 KB，共 412 格。NVS 位置不變，舊設定會保留。先寫影像再寫標頭，寫到一半斷電只會少一張。編號不重複使用，存滿時覆蓋最舊的。

**實機量測。** 為了從 USB 檢查，暫時加入讓板子呼叫自己 API 的程式，測完已移除。

| 項目 | 結果 |
| --- | --- |
| 拍一張 | 相機 94–160 ms，寫入 Flash 83–116 ms，API 回應 0.25–0.5 秒 |
| 照片 | 從 `/photo` 讀回的 JPEG 完整，畫面正常，約 11.5 KB |
| 封包率 | 相機關閉、待機、每 2–3 秒拍一張，都是每秒約 100 筆，丟棄 0 |
| 剩餘記憶體最低值 | 自動拍照時約 29 KB；自我測試時 5.3 KB，其中測試程式本身占約 23 KB |

**封包中斷 1 秒。** 一開始拍照期間出現過感測中斷。原因是 ping 逾時預設為 1 秒，漏掉一個回覆就會停送 1 秒，相機關閉時也會發生。逾時改為 50 ms 後，40 秒的紀錄中最長間隔為 55 ms。

**減少記憶體用量。** 照片分成 1 KB 傳送，相簿每頁 12 張，縮圖逐張載入。

**時間。** 實測期間板子沒有從 NTP 取得時間，原因未查。因此網頁開啟時會把裝置時間交給板子，只在板子還沒有時間時採用，同一次開機先前拍的照片也會補上時間。

已用模擬板子檢查拍照、刪除、分頁、存滿覆蓋、讀不到相機、相機逾時、校時，以及桌面與手機寬度。**尚未測試：** 現場走動觸發的拍照、真實瀏覽器連到板子的相簿、長時間運作。部分畫面過曝，曝光尚未調整。

## 移交前補錄與接手驗收

**原場地五段補錄已通過檔案與封包驗收，組員接手驗收待執行。** 補錄前有 28 組配對的 `.log` 與 `.json`，包含 9 組 T07 三輪資料、15 組靜止複驗、4 組早期試錄。以 T07 九組作為原場地基準，再用本次補錄補上短暫經過的起訖時間、較長的空房及未走動對照，以及走動先於空房的錄製順序。

### 交板前在原場地補錄

用原筆電、同一塊 ESP32-S3 及原場地 AP 錄製。五段依表格順序執行，存到 `.\captures\handoff\source`，共 15 分 20 秒。每段的秒數從 CLI 顯示 `正在錄製至` 起算，10 秒倒數另計。若交板時間有限，優先完成第 1、2 段和場地配置紀錄。

| 順序 | 秒數 | `--label` | 操作 |
| --- | ---: | --- | --- |
| 1 | 260 | `handoff-src-pass` | 前 20 秒保持空房。依現場量測，每次經過約 10 秒，以 30 秒為一個週期，在第 20、50、80、110、140、170、200、230 秒開始走動，共 8 次。走完後待在感測區外，讓每次走動之間有約 20 秒安靜間隔。記下每次實際起訖秒數，最後一次走完後維持空房直到錄製結束。 |
| 2 | 300 | `handoff-src-empty` | 人員全數離開房間，連續錄 5 分鐘。記下開門或其他干擾時間。 |
| 3 | 240 | `handoff-src-no-walk` | 一人在標記位置坐著正常使用筆電，維持 4 分鐘。若有起身或走動，記下起訖時間，供分析時標記。 |
| 4 | 60 | `handoff-src-walk-first` | 倒數結束前開始沿固定路線來回走動，持續到提示音。 |
| 5 | 60 | `handoff-src-empty-after-walk` | 接續第 4 段，在倒數時完成清場。這一對用於補足走動先錄、空房後錄的順序。 |

第 1 段在專案根目錄以 Windows PowerShell 執行 `& $idfPython -m recording.cli record-walk`。程式會使用表中的 260 秒、場次標籤及儲存資料夾，視窗每秒更新經過時間與動作提示。由能看到受測者的操作員保持終端機焦點，在受測者實際開始與停止走動時各輕按一次空白鍵。每次按鍵的事件種類及錄製起算秒數會存入配對 JSON 的 `walk_annotations.events`，錄完確認有 8 組起訖。第 2 至第 5 段使用原本的 `record --label`。

- [ ] 用簡圖或照片標記 AP、板子、高度與天線朝向、走動路線及距離。記錄頻道、門窗狀態、日期時段及操作員位置。
- [x] 五段已留存配對的 `.log` 與 `.json`，狀態為 `complete`，並以[離線重播](../README.md#離線重播與繪圖)驗證雜湊、有效封包率、解析失敗與最長封包間隔。中斷或錄錯時加 `-retry01` 重錄。
- [ ] 交付開發板、已驗證可傳資料的 USB 線與場地筆記。用組內 USB 交付原 T07 九組與本次五組資料，保留各組 `.log` 與配對 `.json` 的原始檔名，另附重播摘要。交付包排除 `config.toml` 與 Wi-Fi 憑證。

### 2026-12-18｜五段補錄驗收結果

五段皆有配對的 CSI `.log` 與擷取資訊 `.json`，JSON 狀態均為 `complete`，原始檔大小及 SHA-256 與 JSON 相符。共錄製 920 秒，重播得到 91,951 筆有效 CSI。封包均來自頻道 3，陣列長度均為 128。每段末尾各有一個錄製停止時留下的不完整行，重播時作為邊界片段略過，表中解析失敗統計以完整行為準。

| 段次與標籤 | 實錄秒數 | 有效筆數 | 有效封包率（筆／秒） | 解析失敗 | 序號缺口／缺失筆數 | 最長封包間隔（ms） |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 `handoff-src-pass` | 260.00 | 25,976 | 99.91 | 0 | 0／0 | 1012.702 |
| 2 `handoff-src-empty` | 300.00 | 29,971 | 99.90 | 0 | 0／0 | 1023.622 |
| 3 `handoff-src-no-walk` | 240.00 | 23,989 | 99.95 | 0 | 0／0 | 1022.542 |
| 4 `handoff-src-walk-first` | 60.00 | 5,995 | 99.92 | 0 | 0／0 | 1010.779 |
| 5 `handoff-src-empty-after-walk` | 60.00 | 6,020 | 100.33 | 0 | 0／0 | 1010.591 |

第 1 段的 `walk_annotations.events` 有 16 筆標記，組成 8 組完整起訖，按錄製時間遞增。各組從錄製開始算起為 21.469–32.609、51.297–61.734、81.156–91.562、111.047–122.359、141.125–152.656、171.406–183.984、201.047–211.203、231.156–242.078 秒。五段均出現約 1 秒的最大封包間隔，後續以 2 秒視窗計算特徵時沿用缺樣篩選。

### 組員接手後重測

第 1 步與第 2 步的接手端冒煙測試已在 2026-12-18 完成，結果與接手筆電環境見[接手筆電環境與走動監控交接](#2026-12-22接手筆電環境與走動監控交接)。來源檔重播與第 3 步待執行。

1. **新筆電部署。** 用交接的板子與 USB 線確認實際 COM 埠。核對 `idf.py --version`，建立本機設定。Wi-Fi 變更時依 [README 的 CLI 步驟](../README.md#用-cli-設定與錄製)執行 `setup`，確認收到 `CSI_DATA` 再錄製。
2. **先核對錄製與重播。** 錄 60 秒，標籤用 `handoff-dst-smoke`，存到 `.\captures\handoff\receiver-smoke`。若原場地可用，沿用原 AP 和板子位置，只換筆電，方便定位序列埠或部署差異。重播核對 `.log` 與 `.json`、CSI 陣列長度、主要封包格式、有效封包率、解析失敗、序號缺口與最長封包間隔。另重播 USB 上的 `handoff-src-pass`，確認原始檔雜湊吻合，並在配對 JSON 核對 8 組走動起訖時間戳。
3. **換場地或 AP 後重測走動。** 同一輪依下表錄製，存到 `.\captures\handoff\receiver-site01`。記下現場配置、頻道與走動起訖。先沿用原場地的特徵與門檻，檢查事件是否觸發、短暫經過是否漏掉、空房與未走動是否誤觸發。若要重新調門檻，用另一個採集時段驗收。

| 順序 | 秒數 | `--label` | 操作 |
| --- | ---: | --- | --- |
| 1 | 60 | `handoff-dst-site01-empty` | 空房對照。 |
| 2 | 60 | `handoff-dst-site01-walk` | 同一人沿標記路線持續走動。 |
| 3 | 120 | `handoff-dst-site01-pass` | 第 20、40、60、80、100 秒各短暫經過一次，記下實際起訖。 |
| 4 | 240 | `handoff-dst-site01-no-walk` | 有人在房內坐著日常使用筆電，記下任何起身或走動。 |

若必須繼續驗證 T08 正式基準，使用獨立時段依[走動採集指引](t07-collection.md)輪換錄製順序。交接各段用於比對訊號品質、走動事件召回與誤觸發，正式門檻以留出時段的結果驗收。

## 後續里程碑

| ID | 啟動條件 | 可交付成果 |
| --- | --- | --- |
| T07 訊號可行性試驗 | 已完成初步離線驗證 | 既有三輪的空房與走動比較、留輪門檻及誤報紀錄。 |
| T08 正式採集與基準 | 原場地移交補錄已完成，待跨時段驗證 | 以採集時段切分訓練與測試，先凍結門檻再測留出場次。報告走動召回率、未走動誤報率與混淆矩陣。操作見[走動採集指引](t07-collection.md)。 |
| T09 硬體盤點 | 已完成 | COM12 實測確認 8 MB Flash、無 PSRAM；已整理相機和 microSD 共接的腳位配置及換板建議。 |
| T10 板上即時判定 | 現有板已實測，待 T08 門檻定案後重驗；獨立供電、斷線重連未測 | `firmware/walk-monitor` 在 ESP32 上判定走動，GPIO33 觸發、狀態燈與區網監控網頁。C 核心與 Python 判定逐窗比對一致，網頁輪詢未見干擾判定。 |
| T11–T15 錄影與通知 | 單張拍照與板上儲存已有實機原型，錄影與通知尚未開始 | 依[獨立監控實作任務](standalone-monitoring-plan.md)分開驗證錄影與通知，再與 T10 整合。 |

## 實作參考

- [Espressif 官方 Router CSI 範例](https://github.com/espressif/esp-csi/tree/master/examples/get-started/csi_recv_router)
- [ESP32-S3 Wi-Fi CSI 格式與設定說明](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/wifi-driver/wifi-vendor-features.html#wi-fi-channel-state-information)
- [Espressif USB Serial/JTAG 裝置識別方式](https://docs.espressif.com/projects/esptool/en/release-v4/esp32s3/esptool/advanced-options.html)
- [Espressif ESP32-S3-MINI-1／MINI-1U 模組資料表](https://documentation.espressif.com/esp32-s3-mini-1_mini-1u_datasheet_en.pdf#page=1)
- [Espressif ESP32-S3-DevKitM-1 板卡與 USB 接孔說明](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitm-1/user_guide.html#description-of-components)
