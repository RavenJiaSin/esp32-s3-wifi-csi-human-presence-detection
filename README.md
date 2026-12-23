# ESP32-S3 Wi-Fi CSI Walking Detection

這個專案用 ESP32-S3 擷取 2.4 GHz Wi-Fi 封包的訊號強度（RSSI）與通道狀態資訊（CSI），判斷固定房間內是否有人走動。最終目標是讓 ESP32 自行偵測走動、觸發攝影機錄影、在本機保存影片並通知電腦。分階段實作見[獨立監控任務](docs/standalone-monitoring-plan.md)。

**T01–T06、T07 初步走動分析、T09 硬體盤點與移交前五段補錄均已完成。** T07 以 RSSI 相鄰差值做留輪測試，判對 3/3 走動段及 3/3 空房段，另有 1/3 舊靜坐段被誤報為走動。五段補錄共取得 91,951 筆有效 CSI，短暫經過段包含 8 組完整起訖時間戳。接手筆電的部署與冒煙測試已通過；板上走動判定韌體（T10）已在現有板運作，換場地重測（site01）及 T08 跨時段驗證仍待執行。詳見[開發日誌](docs/development-log.md)、[移交前補錄與接手驗收](docs/development-log.md#移交前補錄與接手驗收)及[接手筆電環境與走動監控交接](docs/development-log.md#2026-12-22接手筆電環境與走動監控交接)。

## 工作區導覽

| 你要做的事 | 從哪裡開始 |
| --- | --- |
| 設定開發板、開始錄製 | 往下看[用 CLI 設定與錄製](#用-cli-設定與錄製)。`recording/` 是日常工具，從 [CLI 入口](recording/cli.py)執行 `setup` 或 `record`，韌體程式與補丁也在這裡。 |
| 填寫本機 COM 埠或 Wi-Fi | 將根目錄的 [config.example.toml](config.example.toml) 複製成 `config.toml`。這是各組員自己的設定檔，Git 會忽略。 |
| 檢查自己錄到的資料 | `analysis/` 是可重複使用的離線工具。用[重播程式](analysis/replay_csi.py)檢查筆數、時間間隔與 CSI 振幅。 |
| 判定是否有人走動 | 用[走動判定](#走動判定)處理已錄好的檔案，或執行 `recording.cli detect` 即時判定。 |
| 讓板子自己判定、觸發並用網頁監看 | 看[板上獨立判定與監控網頁](#板上獨立判定與監控網頁)。韌體原始碼在 `firmware/walk-monitor/`。 |
| 查看之前的測試成果 | `validation/t06/` 有首次 **60 秒測試**的[統計](validation/t06/csi-replay-summary.json)與[振幅圖](validation/t06/csi-amplitude.png)。`validation/readme-smoke/` 有[依 README 從頭部署與錄製的驗證摘要](validation/readme-smoke/summary.json)。 |
| 查安裝、手動燒錄或排錯 | [手動部署與排查](docs/deployment.md)包含實測硬體與軟體版本、ESP-IDF 安裝與韌體重建步驟。 |
| 查專案規劃與進度 | [專案規劃](docs/project-plan.md)說明正式實驗與階段門檻，[開發日誌](docs/development-log.md)保留各任務的實測與決策。 |

錄製時可將輸出存到專案下的 `captures/`，重播的圖和統計可寫到 `replay-results/`。這兩個資料夾會在使用時建立，Git 會忽略其內容。原始 CSI 紀錄會保留路由器的硬體位址。

## 用 CLI 設定與錄製

以下以第一次接手的 Windows 組員為例。先確認取得的專案副本內有 `recording/cli.py` 與 `config.example.toml`，並準備 ESP32-S3 開發板、USB 資料線和測試用 2.4 GHz Wi-Fi。第一次部署依序做步驟 1–6。之後沿用相同的板子、COM 埠和 Wi-Fi，只要開好步驟 1 的 PowerShell 環境，就能從步驟 5 開始錄製。

### 步驟 1｜開啟 ESP-IDF PowerShell 並進入專案資料夾

1. 從桌面或開始功能表開啟 ESP-IDF 安裝器建立的 `IDF_v6.1.1_Powershell`。如果電腦還未安裝 ESP-IDF，先照[安裝並啟用 ESP-IDF](docs/deployment.md#1-安裝並啟用-esp-idf)完成安裝。
2. 在檔案總管打開包含 `README.md` 和 `config.example.toml` 的專案資料夾，從位址列複製完整路徑。把下面單引號裡的文字換成你複製的路徑，保留引號，再在同一個 PowerShell 視窗逐行執行。

   ```powershell
   Set-Location -LiteralPath '貼上你的專案資料夾完整路徑'
   Get-Item .\recording\cli.py, .\config.example.toml
   $env:PYTHONUTF8 = '1'
   idf.py --version
   git --version
   $idfPython = Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe'
   & $idfPython --version
   ```

3. 確認 `Get-Item` 找得到兩個檔案，`idf.py --version` 顯示 `ESP-IDF v6.1.1`，Git 與 Python 也各自顯示版本。後續命令都在這個視窗執行。如果另開視窗，重做本步驟以設定 `$idfPython`。

### 步驟 2｜接上開發板並確認 COM 埠

1. 把 USB 資料線插在開發板的 **ESP32-S3 USB Port**，接到電腦。
2. 在 Windows 開啟「裝置管理員」→「連接埠（COM 和 LPT）」，觀察插拔時哪個 COM 埠會消失、重新出現。記下編號，例如 `COM12`。每台電腦的編號可能不同。
3. 關閉 Arduino IDE 的序列監視器或 `idf.py monitor`，讓 CLI 可以開啟該 COM 埠。

### 步驟 3｜建立並填寫 `config.toml`

在專案資料夾執行下列命令。已有 `config.toml` 時會直接開啟原檔。

```powershell
if (!(Test-Path -LiteralPath .\config.toml)) {
    Copy-Item .\config.example.toml .\config.toml
}
notepad .\config.toml
```

在記事本把以下三個欄位改成實際值，按 `Ctrl+S` 儲存後關閉記事本。網路使用 2.4 GHz WPA2-Personal，`ssid` 是 Wi-Fi 清單上顯示的完整名稱。

```toml
[serial]
port = "COM12"

[wifi]
ssid = "Your-2.4GHz-WiFi"
password = "ReplaceWithActualPassword"
```

`config.toml` 與燒錄映像均含 Wi-Fi 設定。`config.toml` 已加入 `.gitignore`，每位組員在自己電腦上填寫即可。

### 步驟 4｜首次部署或更換 Wi-Fi 時燒錄韌體

如果板上已燒錄本專案的 Router CSI 韌體，且仍使用原先設定的 Wi-Fi，直接進到步驟 5。首次部署、變更 SSID 或密碼時，使用下列指令把設定編入韌體。此步驟會覆寫目前板上的應用程式，首次執行需要 Git 及網路下載官方範例。

```powershell
& $idfPython -m recording.cli setup
```

畫面會依序顯示準備官方範例、編譯和燒錄。首次編譯可能需要幾分鐘，詳細輸出寫在本機日誌。看到 `燒錄完成。可以執行 record。` 後再進到步驟 5。如果出現錯誤，先確認步驟 1 的版本、步驟 2 的 COM 埠，再查看錯誤訊息列出的本機日誌。建置目錄為 `%LOCALAPPDATA%\Espressif\projects\wifi-csi-cli\csi_recv_router`。

### 步驟 5｜錄製一段 CSI

1. 執行以下命令。`t07-walk-r01-move` 是選填的場次標籤，會出現在檔名中，代表走動驗證第一輪的走動段。若不需要標籤，執行 `& $idfPython -m recording.cli record` 即可。

   ```powershell
   & $idfPython -m recording.cli record --label t07-walk-r01-move
   ```

2. 顯示 `儲存資料夾：` 時，輸入完整路徑，或輸入 `.\captures` 在專案資料夾下建立 `captures/`，再按 Enter。資料夾不存在時，程式會嘗試建立。
3. 顯示 `錄製秒數：` 時，輸入 `60` 並按 Enter，代表錄製 60 秒。
4. 程式會顯示 `等待 COM12 的 CSI_DATA…`（COM 編號以你的設定為準）。確認收到有效資料後，才從 `10 秒後開始錄製` 倒數。這 10 秒可用來離開感測區或就位。畫面出現 `正在錄製至…` 時開始計算你輸入的錄製秒數。

如果 **15 秒內沒收到有效 CSI**，程式會在倒數前結束。先確認設定檔的 COM 編號，關閉其他序列監視器，並確認板上是 Router CSI 韌體且原先設定的 Wi-Fi 可用。Wi-Fi 變更時，修改 `config.toml` 後回到步驟 4。

移交補錄的短暫走動段可在互動式 Windows PowerShell 執行 `& $idfPython -m recording.cli record-walk`。程式按 260 秒的排程顯示即時秒數及動作提示。保持終端機焦點，在實際開始及停止走動時各按一次空白鍵，標記會寫入錄製資訊 JSON。完整時間表見[移交前補錄與接手驗收](docs/development-log.md#移交前補錄與接手驗收)。

### 步驟 6｜確認錄製結果

畫面出現 `錄製完成。` 後，電腦會播放提示音。保留終端機顯示的 `正在錄製至…` 與 `擷取資訊：…` 兩個檔案路徑。兩者在同一資料夾，檔名的時間戳與場次標籤相同。

| 檔案 | 如何使用 |
| --- | --- |
| `csi-serial-*.log` | 原始序列資料。保留原檔，重播時會檢查其雜湊。 |
| `capture-*.json` | 擷取時間、時長、場次標籤、檔案雜湊與狀態。完整錄製的 `status` 為 `complete`。 |

錄製中按 `Ctrl+C` 或發生序列埠讀取錯誤時，已寫入的內容會保留，擷取資訊會標記中斷或失敗。要檢查封包率或畫圖，拿同一場的兩個檔案執行[離線重播](#離線重播與繪圖)。

若需要切換多份設定，可執行 `& $idfPython -m recording.cli --config '你的設定檔路徑.toml' record`。只負責錄製的電腦也可使用已安裝 `pyserial` 的 Python 3.11 以上版本，把命令中的 `& $idfPython` 換成 `python`。

## 離線重播與繪圖

1. 另開一個一般 PowerShell，用步驟 1 的 `Set-Location` 切到同一個專案資料夾。執行 `python --version`，確認是 Python 3.12。第一次執行以下命令，把分析套件裝到專案自己的 `.venv`。

   ```powershell
   python -m venv .venv
   & .\.venv\Scripts\python.exe -m pip install numpy==1.26.4 matplotlib==3.9.2
   ```

2. 把步驟 6 顯示的兩個**完整路徑**分別貼到下方單引號中。最後一個參數是重播結果的資料夾。分析其他場次時可以改成新的資料夾名稱，保留前一次的結果。

   ```powershell
   $rawLog = '貼上正在錄製至所顯示的 .log 路徑'
   $metaFile = '貼上擷取資訊所顯示的 .json 路徑'
   & .\.venv\Scripts\python.exe -m analysis.replay_csi $rawLog $metaFile .\replay-results\t07-walk-r01-move
   ```

成功後，輸出資料夾會有 `csi-replay-summary.json` 和 `csi-amplitude.png`。先看 `valid_records_per_capture_second`（每秒有效筆數）、`parse_failures`（解析失敗列數）及 `maximum_device_interval`（相鄰有效封包最長間隔）。錄製成功表示檔案已存妥，正式採集時還要用這三項檢查資料品質。

T06 原始檔位於原測試電腦的 AppData。其他組員可先參考[既有 T06 統計](validation/t06/csi-replay-summary.json)，再用自己的錄製檔重播。

## 走動判定

[走動判定模組](analysis/walk_detection.py)以裝置時間從第一筆封包起切 2 秒視窗，每個視窗分成 20 格（每格 100 ms），只用主要封包格式，至少 16 格有資料才計分，缺的格不列入計算。每個視窗有兩個分數：

| 分數 | 算法 | 預設門檻 |
| --- | --- | --- |
| **RSSI** | 每格取最後一筆 RSSI，計算相鄰絕對差值的平均（dB） | 0.4 dB |
| **CSI** | 2 秒內的振幅變化：每個封包算出 62 個子載波的振幅並除以整體強度，每格取平均，再把各子載波在各格間的變異數加總後開根號。畫面以 % 顯示 | 0.025（顯示為 2.5%），**暫定值** |

`--mode` 決定怎麼合併：`both`（預設）兩者都達門檻才算走動，`either` 任一達門檻就算，`rssi` 只看 RSSI，也就是原本的 T07 方法，`csi` 只看 CSI。CSI 分數不受整體訊號強弱影響，用來排除發送端功率跳動這類只有 RSSI 在變的情況。

**CSI 門檻還沒有用標記過的錄製資料校準。** 0.025 由[開發日誌](docs/development-log.md#2026-12-23csi-分數改為-2-秒內的振幅變化)中沒有標記走動的錄製推估，平穩與變動的視窗仍有重疊，請在現場校準。需要指定時用 `--csi-threshold`，0.01 代表 1%。2026-12-23 以前的 CSI 分數與門檻是另一種算法，不能互相比較。

RSSI 以整數 dB 回報，分數等於 19 次相鄰變化中 1 dB 跳動的次數除以 19。預設門檻 0.4 dB 代表至少 8 次跳動（0.421 dB），是不分場地的通用值：原場地與目前場地的安靜時段多為 0–4 次，偶有 7 次的單一尖峰，走動段則在 10 次以上。剛開始走動的那一個視窗可能未達門檻。T08 驗證或特定場地需要時，可用 `--threshold` 指定。

判定已錄好的一段，同時印出每個視窗的結果，並把 `walk-detection.json` 存到指定資料夾。整段分數取完整視窗的中位數，適用於全程空房或全程走動的錄製；中途才開始走動的錄製請看各視窗的判定。

```powershell
& .\.venv\Scripts\python.exe -m analysis.walk_detection $rawLog $metaFile --output .\replay-results\t07-walk-r01-move
```

即時判定在步驟 1 的 ESP-IDF PowerShell 執行，畫面每 2 秒顯示一次結果，按 `Ctrl+C` 結束。判定期間 COM 埠被占用，結束後才能錄製。

```powershell
& $idfPython -m recording.cli detect
```

修改判定程式後，在專案資料夾執行 `& .\.venv\Scripts\python.exe -m unittest discover -s tests` 跑單元測試。

要比較不同的 CSI 算法，先錄幾段已知「沒人走動」和「全程有人走動」的檔案，再執行：

```powershell
& $idfPython -m analysis.compare_csi_scores --idle captures\idle.log --walk captures\walk.log
```

它列出每種算法的區分能力（1 是完全分開，0.5 等於亂猜）、漏掉走動與誤報的比例。門檻是在同一批資料上挑的，數字會偏樂觀，採用前要用另一個時段的錄製再驗證。

## 板上獨立判定與監控網頁

[走動監控韌體](firmware/walk-monitor/)把上面的走動判定移到 ESP32 上執行。板子接上任何 USB 電源就會自己連 Wi-Fi、對路由器發 100 Hz ping 並判定走動，不需要電腦。判定結果會：

- **觸發輸出**：走動期間 GPIO33 輸出高電位，停止後回到低電位。要接什麼硬體還沒決定，先用這支腳位當通用觸發訊號。
- **板上 RGB 燈（GPIO48）**：閃爍代表還沒準備好或有問題，恆亮代表正常運作。
  - 藍色慢閃：開機正在連 Wi-Fi，或斷線後重連中。
  - 白色慢閃：已連上 Wi-Fi，等待第一個判定結果。
  - 綠色恆亮：正常運作，沒有人走動。
  - 紅色恆亮：有人走動（Wi-Fi 斷線時仍維持到走動結束，與 GPIO33 一致）。
  - 黃色快閃：已連上 Wi-Fi，但收不到可用封包（感測中斷）。
- **監控網頁**：同一個 Wi-Fi 下用瀏覽器開 `http://csi-walk.local/`。Windows 的 `.local` 解析不穩定，開不了時改用路由器分配的 IP，例如 `http://192.168.0.31/`；IP 可在路由器的連線裝置清單或 `/api/status` 查到。網頁顯示目前狀態、兩個訊號離門檻多近、最近 2 分鐘的 RSSI 分數、CSI 分數與最後判定、過去 24 小時的走動、事件紀錄與封包率。分數圖中顏色醒目的長條代表該訊號達門檻，下方色帶是合併後的判定，滑過或點選長條可看該視窗的兩個分數。也能修改判定方式、兩個門檻、停止判定的視窗數、觸發輸出與 USB CSI 輸出。設定存在板上，重開機後保留。

板上判定與 `analysis.walk_detection` 使用同一套規則，預設 RSSI 和 CSI 都達門檻才算走動。加入 CSI 的版本已燒錄到實機並正常運作，兩個門檻都要依場地校準。事件規則如下：

- 板子每 0.5 秒用剛過去的 2 秒重新判定一次，任一次判為走動即開始走動。網頁圖表仍是每 2 秒一根長條；電腦端的 `detect` 仍是每 2 秒判定一次。
- 連續 6 秒未判為走動才算停止，可在設定的「停止判定」調整。
- 2 秒視窗分成 20 格，最多可缺 4 格。連續 6 秒資料不足，或 5 秒沒有封包，判為感測中斷（黃燈）；資料足夠後恢復判定。
- 判定方式可選兩者都達門檻、任一達門檻、只看 RSSI 或只看 CSI。

網頁另有這些功能：

- **過去 24 小時**：走動次數、走動時間與上次走動，圖上每根長條是 10 分鐘（手機上是 30 分鐘）。紀錄只放在記憶體，重開機後清空。
- **提示音**：按右上角的「提示音」開啟，開始走動時響一次。網頁要開著，最好留在前景：放到背景時，瀏覽器可能會放慢更新，提示音最慢可能晚約一分鐘。重新整理後，瀏覽器要求先點一下頁面才能出聲。
- **下載 CSV**：可下載網頁開著期間每個 2 秒視窗的分數與判定，也可下載校準時錄到的分數。
- **外觀**：在「設定」選擇跟隨系統、淺色或深色。選了立即生效，記在該裝置的瀏覽器，不影響其他人。

### 校準門檻

門檻會隨房間、路由器和板子位置改變，換場地後在監控網頁的「校準」區塊做一次，約 3 分鐘：

1. 依序按「開始」錄「沒人走動」和「有人走動」。每一步有 15 秒準備，再錄 1 分鐘，可以個別重錄。過程中不要關閉或重新整理頁面。
2. 網頁列出四種判定方式各自的最佳門檻、漏掉走動與誤報的視窗數，並標出建議。下方的「預估」是換一批資料時可能的錯誤，比上面的數字可信；預估錯誤太多時不給建議。按「套用建議」才會改變板子設定，按「改回原本門檻」可還原。
3. 按「驗證目前設定」再錄一輪。這一輪只計算錯誤、不改門檻，比校準時的數字可信，最好換個時段做。

兩步都錄完後，網頁也會比較目前的 CSI 算法和「忽略半秒內跳動」的算法。後者只用來比較，不影響判定；差距可能只是運氣時，網頁會說分不出高下。

走動與未走動的分數混在一起時，網頁不會給建議，請移動板子或路由器後重做。每一步只有 30 個視窗，結果用來找出大致門檻，不能當作正式準確率。

### 拍照與相簿

接上 OV7725 相機後，板子會自己拍照並存進內建 Flash，不需要 SD 卡或電腦。沒接相機時，走動判定照常運作。

- **自動拍照**：開始走動時拍一張，之後每 10 秒一張，每次走動最多 5 張。可在網頁設定關閉「走動時自動拍照」。
- **手動拍照**：在監控網頁的「相片」區塊按「拍照」。
- **相簿**：每張顯示拍攝時間、當下有沒有人走動、手動或自動。點開可看當時的 RSSI 與 CSI 分數、門檻、判定方式、Wi-Fi 訊號與封包率，也能下載或刪除。

照片是 320×240 黑白 JPEG，每張約 11 KB，最多存 412 張，斷電後保留，存滿時覆蓋最舊的。板子優先向網路校時；連不到外網時，用第一個打開網頁的裝置時間。每次開機後若都沒有取得時間，該次照片只會顯示開機後多久拍的。

**監控網頁沒有登入功能，同一個 Wi-Fi 的人都能看到、拍攝和刪除照片。** 拍攝前請先取得入鏡者同意。

接線見[開發日誌的腳位表](docs/development-log.md#相機與-microsd-腳位)，模組上印的 D2–D9 對應表中的 D0–D7。相機只能接 3.3V。要單獨檢查接線，可燒錄 `firmware/camera-test/`，它不用 Wi-Fi，會從 USB 回報晶片編號、訊號線狀態與一張照片。

### 燒錄與測試

燒錄方式與步驟 4 相同，在步驟 1 的 ESP-IDF PowerShell 執行。此指令會覆寫板上的 Router CSI 錄製韌體，Wi-Fi 設定同樣讀自 `config.toml`，只寫入本機建置目錄 `%LOCALAPPDATA%\Espressif\projects\wifi-csi-cli\walk-monitor`，不會進到專案資料夾。

```powershell
& $idfPython -m recording.cli setup-monitor
```

這個韌體預設仍從 USB 輸出與錄製韌體相同格式的 `CSI_DATA`，所以 `record`、`record-walk` 與 `detect` 照常可用。要改回純錄製韌體時再執行一次 `setup`。

手機熱點的 RSSI 會以 2 dB 為一階跳動，空房也會被判為走動，請接 2.4 GHz 路由器使用。要檢查網頁輪詢是否干擾判定，執行 `& $idfPython -m recording.web_load_test --host <板子 IP>`，結果與方法見[開發日誌](docs/development-log.md#板上監控韌體網路與網頁)。

修改判定核心 `firmware/walk-monitor/components/walk_core/` 後，執行單元測試。測試會用本機 gcc（PATH 上的 `gcc`、MSYS2 的 `C:\msys64\usr\bin\gcc.exe`，或環境變數 `WALK_CC` 指定的編譯器）編譯 C 核心，並與 Python 判定逐窗比對，包含 `captures/` 內所有錄製檔；找不到編譯器時這些測試會略過。照片儲存 `components/photo_store/` 也用同一個編譯器測試。網頁的校準計算由 `firmware/walk-monitor/host_test/test_calibration.mjs` 測試，需要 Node 18 以上，沒有時略過。

## 正式實驗要做什麼

| 任務 | 工作內容 | 目前進度 |
| --- | --- | --- |
| **T07 訊號可行性** | 用既有三輪比較空房與走動，檢查同一特徵能否跨輪區分。 | 初步離線比較已完成 |
| **T08 正式採集與基準** | 依[走動採集指引](docs/t07-collection.md)輪換空房與走動的錄製順序。按獨立採集時段切分訓練與測試，報告走動召回率與未走動時的誤報率。 | 原場地五段補錄及接手筆電冒煙測試已通過。待錄製新場地 `site01`、完成跨時段驗證與定案門檻。 |
| **T09 硬體盤點** | 確認 PSRAM 與攝影機、microSD 的候選腳位。 | 已完成。現有 DevKitM-1 有 8 MB Flash、無 PSRAM。 |
| **T10 板上即時判定** | ESP32 在板上判定走動，透過 GPIO33 輸出觸發，並提供 RGB 狀態燈與區網監控網頁。 | **已有實機原型。** 現有 DevKitM-1 已燒錄並驗證板上判定、GPIO 狀態回報及網頁。C 核心與 Python 判定逐窗比對一致。 |
| **T11–T15 錄影、通知與整合** | 驗證攝影機與 microSD、錄出可播放的影片、通知電腦，最後整合並做獨立運作驗收。 | **拍照已完成實機原型。** OV7725 單張照片可存入內建 Flash 並在網頁瀏覽。錄影、microSD 與通知尚未開始。 |

### T10 待驗證項目

- 逐項目視確認 RGB 狀態燈各模式。
- 只接 USB 電源、拔除電腦資料連線時的長時間運作，以及斷電後自動恢復。
- Wi-Fi 斷線後自動重連，並確認斷線與恢復期間的燈號和 GPIO33 狀態。
- GPIO33 接上實際負載後的觸發。
- 現場走動時自動拍照的時機與畫面，以及多台裝置同時瀏覽相簿時的記憶體餘裕。
- 家用路由器下的網頁輪詢負載測試。現有負載測試是在手機熱點下執行。
- T08 門檻定案後，在實機重驗走動判定。

採集條件、進度與結果記在[開發日誌](docs/development-log.md)。完整試驗設計見[專案規劃](docs/project-plan.md)。
