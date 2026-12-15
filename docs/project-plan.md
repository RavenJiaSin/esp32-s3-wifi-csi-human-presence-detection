# ESP32-S3 Wi-Fi CSI 人體感測與身分辨識專案規劃

這份文件記錄兩階段的研究設計。操作錄製工具請從 [README](../README.md) 開始，T01–T06 的實測結果見 [開發日誌](development-log.md)。

## 1. 專案概述

本專案使用 ESP32-S3-MINI-1 擷取 Wi-Fi 通道狀態資訊（Channel State Information, CSI），在固定室內環境中研究無線訊號是否能用於人體感測。

專案採取分階段實作：

1. **Phase 1：人體存在偵測（Human Presence Detection）**。判斷固定環境中是否有人，不要求辨識姿態或身分。
2. **Phase 2：已知人員身分辨識（Known Person Identification）**。Phase 1 達到可接受的穩定度後，再研究能否從三位已知人員中辨識出目前的人員。

兩個階段沿用相同的硬體與 CSI 資料擷取架構。Phase 2 是後續擴充目標，不是 Phase 1 的必要條件。

## 2. 專案範圍與限制

### 2.1 預計實作範圍

- 使用一塊 ESP32-S3-MINI-1 作為 Wi-Fi 感測節點。
- 使用現有的 2.4 GHz Wi-Fi Router 提供無線封包。
- 透過 USB Serial 將 ESP32 擷取的資料傳送至電腦。
- 使用 Python 進行資料整理、視覺化與模型訓練。
- 優先研究 CSI 振幅（Amplitude），初期不要求處理相位。
- 實驗限定在固定室內環境，不追求跨房間或跨環境泛化。
- 不實作人體姿態估計（Pose Estimation）、骨架還原或人體定位。

### 2.2 不在第一版範圍內

- 多節點 ESP32 Mesh。
- 多房間或跨環境人體辨識。
- 即時人體骨架或關節位置估計。
- 陌生人身分辨識。
- 額外攝影機、PIR 感測器或其他專用感測硬體。

## 3. 硬體與系統架構

### 3.1 最小硬體需求

| 項目 | 用途 |
|---|---|
| ESP32-S3-MINI-1 開發板 | 擷取 Wi-Fi CSI |
| 現有 2.4 GHz Wi-Fi Router | 提供 Wi-Fi 封包 |
| 電腦 | 編譯、燒錄、接收資料及執行 Python 分析 |
| USB 傳輸線 | ESP32 與電腦之間的供電及 Serial 通訊 |

第一版不需要購買第二塊 ESP32 或其他感測器。實際操作前仍須確認開發板的 USB 連線、供電、燒錄及 ESP-IDF 支援狀況。

### 3.2 資料流程

```text
2.4 GHz Wi-Fi Router
        |
        | Wi-Fi packets
        v
ESP32-S3-MINI-1
        |
        | Raw CSI / packet metadata
        v
USB Serial
        |
        v
Computer
        |
        v
Python preprocessing
        |
        v
Machine Learning / Deep Learning model
        |
        v
Presence: Empty / Occupied
        |
        v
[Phase 2] Person A / Person B / Person C
```

## 4. Phase 1：人體存在偵測

### 4.1 目標

判斷固定室內環境中是否有人，輸出兩種結果：

- `Empty`：無人。
- `Occupied`：有人。

本階段不辨識是誰，也不估計人體姿態或位置。核心問題是：在固定環境中，人體存在是否會造成可重複觀察、且足以區分有人與無人的 CSI 時序差異。

### 4.2 CSI 資料擷取

優先確認 ESP32-S3 能否穩定取得**逐封包原始 CSI 資料**，而不只是 RSSI、封包計數、Motion Score 或其他摘要統計值。

建議先參考 Espressif 官方 `esp-csi` 專案及 `csi_recv_router` 範例：

- Repository：<https://github.com/espressif/esp-csi>
- Router 接收範例：<https://github.com/espressif/esp-csi/tree/master/examples/get-started/csi_recv_router>

擷取階段應確認：

1. ESP-IDF 可針對 ESP32-S3 成功編譯範例。
2. 韌體可正常燒錄及啟動。
3. ESP32 能依範例設計取得 Router 相關封包的 CSI。
4. CSI callback 能持續觸發，且資料格式可解析。
5. 可透過 USB Serial 將資料傳送到電腦並保存。
6. 保存的內容確實包含 CSI 子載波資料，而非只有 RSSI 或經過彙整的分數。

資料記錄欄位可依實際 SDK 格式調整，初步建議包含：

| 欄位 | 說明 |
|---|---|
| `timestamp` | 封包接收時間 |
| `packet_id` | 封包序號或自行建立的紀錄序號 |
| `rssi` | 接收訊號強度，若 SDK 有提供 |
| `csi_length` | CSI 資料長度 |
| `csi_data` | 原始 CSI 資料 |
| `environment_label` | `Empty` 或 `Occupied` |
| `session_id` | 資料收集場次 |
| `condition` | 無人、有人靜止或有人移動等情境 |

### 4.3 最小可行性測試

正式建立資料集前，先進行短時間測試，確認 CSI 是否會隨人體活動產生可觀察的變化。

固定 Router、ESP32 及其相對位置，初步收集以下情境：

| 情境 | 操作 | 標籤 |
|---|---|---|
| 無人 | 房間內無人活動 | `Empty` |
| 人體靜止 | 一人在固定區域站立或坐著 | `Occupied` |
| 人體移動 | 一人在固定區域內走動 | `Occupied` |

每種情境可先收集約 60 秒作為初步觀察資料。這只是測試起點，不代表正式資料集的樣本量已足夠。

使用 Python 繪製 CSI 振幅隨時間變化的圖表，檢查：

- 是否能連續取得 CSI。
- 資料是否有大量遺失或格式錯誤。
- 人體移動時是否出現可重複的訊號變化。
- 人體靜止時是否仍有可辨識的差異。
- 無人情境下的背景波動是否會造成誤判。

**注意：人體移動造成 CSI 變化，不等於系統已能偵測人體存在。** 若只用移動資料訓練，模型可能學到的是動作，而不是靜止人體的存在。因此靜止人體必須納入測試與資料集。

### 4.4 模型與資料處理

建議先建立簡單基準，再使用深度學習：

1. 將連續 CSI 資料切成固定長度的時間視窗（Time Window）。
2. 初期以 CSI 振幅作為主要輸入。
3. 進行必要的資料清理、正規化及特徵檢查。
4. 可先建立傳統機器學習基準，例如 SVM 或 Random Forest。
5. 再使用 1D-CNN（One-Dimensional Convolutional Neural Network）進行二元分類。

第一階段模型輸出：

```text
Empty
Occupied
```

模型架構與視窗長度應依實際 CSI 封包率、資料形狀及驗證結果決定，不應在尚未取得資料前假定固定輸入維度。

### 4.5 評估方式

建議記錄：

- Accuracy：整體分類正確率。
- Precision：預測有人時，實際有人的比例。
- Recall：實際有人時，成功偵測的比例。
- F1-score：Precision 與 Recall 的綜合指標。
- Confusion Matrix：觀察無人誤判為有人，以及有人漏判為無人的情形。

特別關注 `Occupied` 類別的 Recall，避免模型只擅長辨識無人情境。

訓練集與測試集應依不同資料收集場次（Session）切分，不可將同一段連續資料切出的相鄰視窗隨機分散到訓練集與測試集，以免資料洩漏（Data Leakage）造成評估結果過度樂觀。

### 4.6 Phase 1 完成條件

達成以下條件後，才視為第一階段完成：

1. ESP32-S3 能穩定取得逐封包原始 CSI。
2. 能連續收集並將資料保存至電腦。
3. Python 能正確解析 CSI，並繪製振幅時序圖。
4. 在重複收集的不同 Session 中，能觀察並驗證有人與無人情境的分類能力。
5. 測試資料包含人體靜止與人體移動，不只包含移動情境。
6. 以未參與訓練的 Session 評估模型，並呈現分類指標及混淆矩陣。

若無法穩定取得 CSI，或有人與無人情境在不同 Session 中無法可靠區分，應先排查資料擷取、封包來源、環境干擾與實驗設計，不宜直接進入身分辨識階段。

## 5. Phase 2：三位已知人員身分辨識

### 5.1 啟動條件與目標

只有在 Phase 1 已能於固定環境中穩定辨識有人與無人後，才投入第二階段。

目標是在有人時，辨識目前的人員是否為三位已知對象之一：

- `Person A`
- `Person B`
- `Person C`
- `Unknown`：不屬於已知三人，或模型無法可靠判斷。

Phase 2 不等於通用的人體身分辨識；研究範圍仍限定在指定的固定環境及封閉集合。

### 5.2 資料集設計

沿用 Phase 1 的 CSI 擷取程式，增加人員標籤及場次資訊。

| 欄位 | 說明 |
|---|---|
| `person_id` | A、B、C |
| `session_id` | 每次獨立收集的場次 |
| `timestamp` | 封包或視窗時間 |
| `csi_data` | CSI 原始資料或處理後表示 |
| `condition` | 靜止、移動等情境 |
| `position` | 人員所在位置；若有記錄，供分析位置混淆使用 |

應讓每位受試者在多個獨立 Session 中提供資料，並以跨 Session 的方式切分訓練與測試資料。

### 5.3 模型方向

可先沿用 Phase 1 的資料前處理流程及 1D-CNN 作為起點，再評估是否需要更複雜的模型。

分類可採兩種設計：

- **四分類：**直接分類為 A、B、C 或無法辨識／未知。
- **兩階段分類：**先判斷有人與否，再對有人資料執行 A、B、C 身分分類，並設置拒絕判斷機制。

第二種方式能沿用 Phase 1 的存在偵測器，但仍須獨立評估身分分類的可靠度。

`Unknown` 不能只用無人資料代替。若要驗證未知人員拒絕能力，必須額外收集不屬於 A、B、C 的人員資料，並設計獨立測試。

### 5.4 主要研究風險

- **位置混淆：**模型可能辨識的是人員站立位置，而非個體差異。
- **Session 混淆：**模型可能記住某次收集時的通道狀態。
- **環境依賴：**家具、門窗、人體姿勢及 Router 狀態都可能影響 CSI。
- **個體差異不足：**三人的 CSI 特徵未必具有穩定且可分辨的差異。
- **未知人員拒絕：**一般 Softmax 分類器即使遇到陌生人，也可能被迫選出 A、B、C 其中一類。

因此應以跨 Session 測試為基本要求，並盡量控制或記錄人員位置與活動情境，避免把位置或收集條件誤認為身分特徵。

## 6. 參考專案

### 6.1 WiFi-Motion-RSSI-ESP32-S3

<https://github.com/soyunomas/esp32-projects/tree/main/WiFi-Motion-RSSI-ESP32-S3>

用途：

- 作為 ESP32-S3 Wi-Fi Motion Sensing 的參考。
- 了解 RSSI／CSI 訊號變化與 Motion 判斷的實作方式。
- 可用來研究專案既有的 CSI 擷取與特徵處理程式。

限制：

- 原專案主要目標是偵測無線通道變化及移動，不是人體身分辨識。
- 不能直接把其 Motion Score 當成三人身分分類資料。
- 必須檢查 S3 版本原始碼，確認能否輸出所需的逐封包原始 CSI；不可僅憑專案名稱或其他晶片版本的 README 推定輸出格式。

### 6.2 Espressif esp-csi

<https://github.com/espressif/esp-csi>

用途：

- 官方 CSI 範例與工具。
- 作為原始 CSI 擷取的優先參考來源。

建議先研究：

<https://github.com/espressif/esp-csi/tree/master/examples/get-started/csi_recv_router>

此範例可作為 ESP32-S3 從 Router 相關 Wi-Fi 封包取得 CSI 的起點。實際支援狀況及設定仍以所使用的 ESP-IDF、晶片 target 與範例版本為準。

### 6.3 WiFi-DensePose

<https://github.com/jfding/wifi-densepose>

用途：

- 了解更進階的 Wi-Fi 人體感測與姿態估計方向。

本專案不以 WiFi-DensePose 為第一版實作目標，因為目前不需要人體姿態估計、多節點部署或骨架重建。

## 7. 建議開發順序

| 順序 | 工作 | 階段 |
|---|---|---|
| 1 | 設定 ESP-IDF 與 ESP32-S3 開發環境 | Phase 1 |
| 2 | 編譯、燒錄並執行官方 CSI 範例 | Phase 1 |
| 3 | 確認原始 CSI callback 與 Serial 輸出 | Phase 1 |
| 4 | 使用 Python 儲存及解析 CSI | Phase 1 |
| 5 | 收集無人、有人靜止、有人移動的短測試資料 | Phase 1 |
| 6 | 繪製 CSI 時序圖並檢查可分性 | Phase 1 |
| 7 | 建立正式資料集及跨 Session 評估 | Phase 1 |
| 8 | 訓練並評估人體存在偵測模型 | Phase 1 |
| 9 | 若 Phase 1 成功，再收集三位人員資料 | Phase 2 |
| 10 | 訓練及評估三人身分辨識模型 | Phase 2 |

## 8. 專案決策原則

本專案採取「先驗證感測，再驗證身分辨識」的策略。

- Phase 1 是必須先完成的獨立目標。
- Phase 1 成功不代表 Phase 2 一定可行。
- 若 Phase 2 無法在跨 Session 測試中可靠區分三人，應如實記錄結果，不應只以隨機切分得到的高準確率宣稱成功。
- 所有實驗結果都應說明測試環境、受試者、資料收集方式及模型評估切分方式。

**第一個最重要的技術驗證不是訓練模型，而是確認 ESP32-S3 能否穩定取得可解析、可保存的逐封包原始 CSI。**
