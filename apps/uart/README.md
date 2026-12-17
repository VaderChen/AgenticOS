# UART 串列埠工具

在「應用程式」的開發工具類別開啟。首次開啟且清單只有一個 USB 串列埠時會預選它，不會自動連線。接上其他轉接器後按「重新掃描」，選取連接埠，依設備設定鮑率、資料位元、同位檢查、停止位元及流量控制，再按「連線」。預設 115200、8N1、無流量控制。實體裝置需要 Linux 核心驅動與讀寫授權。程式排除系統作用中的主控台，不會變更裝置權限。

可用「虛擬迴路測試」在程序內建立一對虛擬終端，測試雙向傳輸。它不會接觸實體設備。文字採 UTF-8，行尾可選無、LF、CR、CRLF。HEX 模式只送輸入的位元組，不加行尾。按 Enter 或傳送每次可送 1 至 4096 位元組。部分寫入時，剩餘位元組會留在 HEX 輸入欄供核對。

時間戳記為畫面收到各批資料的本機時間。暫停顯示時仍會持續接收。後端保留最近 256 KiB，溢出時回報丟失量。畫面保留最近 1000 批或 128 KiB，由較小上限決定。複製上限為 16 KiB。中斷連線、關閉視窗或桌面鎖定會釋放串列埠。

## 開啟授權連線

在 Codex 輸入「開啟 UART 串列埠工具」，或在終端機執行 `agenticos --uart open`。右上角的「授權連線」只在所選裝置缺少讀寫權限時出現。MCP 工具 `uart_open` 回傳的 `requested` 僅表示桌面已接受開啟視窗要求，實際授權仍須在本機操作。

按「虛擬自測」、執行 `agenticos --uart selftest` 或呼叫無參數的 `uart_selftest`，都會透過獨立虛擬終端驗證 0x00 至 0xFF 的傳輸順序。結果包含 `passed`、`sent` 與 `received`，無法用來判定實體裝置或線材是否正常。

## 本機介面

Agent 可用 MCP 工具 `uart_ports` 查裝置，或用 `agenticos --find-tools app:development.uart` 搜尋。CLI 可以使用 `agenticos --uart list` 列舉裝置。持續執行 `agenticos --uart session` 時，每行輸入一個 JSON 要求，每行輸出一筆回覆。以下指令使用虛擬迴路。

```sh
agenticos --uart session <<'UART'
{"op":"open","port":"loopback","baud":115200,"bits":8,"parity":"none","stop":1,"flow":"none"}
{"op":"write","hex":"48690D0A"}
{"op":"read"}
{"op":"close"}
UART
```

實體埠使用清單內的名稱，例如 `ttyUSB0`。同位檢查可填 `none`、`even`、`odd`。流量控制可填 `none`、`rts` 或 `xon`。`sent` 為已寫入的位元組數，`read` 會立即回傳目前可讀的 `hex`、待讀的 `pending` 與溢出量 `lost`。裝置回覆有延遲時需再次讀取。

## 裝置識別與讀寫權限

選取連接埠時，設定列會顯示目前帳號是否具備讀寫權限。USB 裝置另列出產品名稱與 VID、PID。這些識別資訊來自轉接器，不能用來認定外接晶片型號。掃描時只查詢裝置節點權限和系統資訊，不開啟串列埠，也不切換 DTR。調整權限或重新插拔後請按「重新掃描」。

CLI、工作階段的 `list` 與 MCP 的 `uart_ports` 均保留 `ports` 名稱清單。對應的 `devices` 最多包含前 128 筆，超出時 `details_truncated` 為 true。每筆包含 `port`、`access` 以及 `usb`。缺少 USB 識別資訊時 `usb` 為 null。系統不收集 USB 序號。

- `read_write` 表示呼叫程序的帳號有讀寫權限，連線仍可能遇到裝置忙碌。
- `denied` 表示缺少讀寫權限。按「授權連線」後，系統會關閉遠端共享，請在本機輸入管理員密碼。授權只供當次連線使用，取消或超過 90 秒就會中止。斷線後需重新授權。CLI 與 MCP 不會代為授權。
- `unknown` 表示無法確認權限，可能已拔除裝置。

若以不同帳號執行 MCP 和桌面應用程式，權限結果可能不同。ESP32 通訊範例見 [AgenticUART](../../examples/esp32/README.md)。
