# ESP32-S3 Wi-Fi CSI 室內走動偵測專案規劃

本專案以 ESP32-S3 與 2.4 GHz Wi-Fi 路由器在固定房間內偵測走動。系統輸出「偵測到走動」或「未偵測到走動」。後者代表在判定時段內未觸發走動訊號，房內可能仍有人。操作從 [README](../README.md) 開始，各項驗證結果見[開發日誌](development-log.md)。

最終交付為 ESP32 獨立運作的事件錄影系統。ESP32 偵測到走動後控制攝影機、保存影片並透過區域網路通知電腦。硬體與錄影整合的依賴和驗收條件見[獨立監控實作任務](standalone-monitoring-plan.md)。

## 硬體與資料流程

| 項目 | 用途 |
| --- | --- |
| ESP32-S3-DevKitM-1 v1.0（ESP32-S3-MINI-1 v1.1） | 擷取 Wi-Fi 封包的 RSSI 與 CSI |
| 2.4 GHz Wi-Fi 路由器 | 提供感測所需封包 |
| USB 資料線 | 供電並讓電腦透過 USB Serial/JTAG 接收資料 |
| Windows 電腦 | 編譯、燒錄、錄製及 Python 離線分析 |

路由器封包經 ESP32-S3 的 Router CSI 韌體擷取，再透過 USB 傳至錄製 CLI。CLI 保留原始序列資料和擷取資訊。離線分析先檢查檔案和封包品質，再從封包中抽取 RSSI 與 CSI 特徵。

逐封包資料保留序號、設備時間戳、RSSI、Wi-Fi 頻道、CSI 陣列長度及原始 I/Q 陣列。輪次與實驗情境記在場次標籤與現場紀錄中。分析前確認原始檔與擷取資訊配對，並檢查陣列長度、解析失敗、序號缺口及最長封包間隔。

## T07 走動訊號可行性

固定路由器與開發板的位置、天線方向、頻道和門窗狀態，分輪對照空房與沿固定路線走動。每段 60 秒，用 CLI 場次標籤記錄輪次與情境，另記進出場等過渡時間。下一批採集的順序與標籤見 [T07 走動採集指引](t07-collection.md)。

先用 RSSI 相鄰差值平均作為走動判定的候選特徵。每 100 ms 取一筆 RSSI，以 2 秒為一組，計算相鄰 RSSI 樣本的絕對差值平均。缺少取樣的視窗排除，並記錄有效視窗數。CSI 振幅波動與複數相關距離可作為比較特徵。三輪留出測試的門檻與結果見[開發日誌](development-log.md)。

## T08 正式採集與驗收

1. 在獨立時段採集測試資料，輪換空房與走動的先後順序。保留一批含房內有人但未走動情境的錄製，以檢查走動誤報。
2. 以採集時段為單位切分資料，同一時段內的錄製及其視窗放在同一組。用訓練資料決定特徵、門檻及最短觸發時間，凍結設定後再評估留出的測試時段。
3. 分別報告走動召回率、未走動誤報率、各情境的測試錄製段數與混淆矩陣。若同時提供 2 秒視窗結果，另列其分母。正式測試前訂定驗收門檻。

## 參考專案

- RSSI 相鄰差值與 CSI 通道變化的參考實作。 [WiFi-Motion-RSSI-ESP32-S3](https://github.com/soyunomas/esp32-projects/tree/main/WiFi-Motion-RSSI-ESP32-S3)
- 本專案使用的 Espressif 原始 CSI 擷取範例。 [Router CSI](https://github.com/espressif/esp-csi/tree/master/examples/get-started/csi_recv_router)
