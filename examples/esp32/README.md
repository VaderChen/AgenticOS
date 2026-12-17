# AgenticOS 與 ESP32 串列埠範例

`AgenticUART/1` 透過 UART0 收發文字，每五秒輸出一次 `ALIVE` 與開機後的毫秒數。程式不啟用 Wi-Fi、藍牙或其他 GPIO。此範例供已確認有 UART0 連線的 ESP32 使用。

## 操作

1. 執行 `agenticos --uart list` 或開啟 UART 應用程式，重新掃描並核對連接埠。帳號須有讀寫裝置的權限。
2. 使用 115200、8N1、無流量控制，行尾選 LF、CR 或 CRLF。
3. 送出 `PING`，確認收到 `PONG AgenticUART/1`。輸入 `INFO` 可讀取晶片名稱、核心數、Flash 位元組數與運行時間。輸入 `ECHO hello` 應收到 `hello`。

每行接受最多 63 個可列印 ASCII 字元。過長或含控制字元的命令會整行捨棄並回覆 `ERR INVALID`，下一行可以繼續操作。

## 自動驗證

關閉其他占用該串列埠的程式。下例使用 `ttyACM0`，執行前請核對實際連接埠。開啟串列埠可能重置開發板。

```sh
python3 examples/esp32/verify_uart.py ttyACM0
```

測試程式以 `agenticos --uart session` 送出三個要求，檢查識別字串、裝置資訊、隨機回送與心跳。它不會刷寫 Flash。Agent 也能以本機 MCP 的 `uart_ports` 查詢連接埠。

## 重新編譯

本次使用 Arduino ESP32 核心 3.3.0，目標為 ESP32-D0WDQ6、16 MiB Flash、DIO、40 MHz。其他型號請先核對板型、分割表與 Flash 容量。

```sh
arduino-cli compile --fqbn esp32:esp32:esp32:FlashSize=16M,FlashMode=dio,FlashFreq=40,PartitionScheme=app3M_fat9M_16MB --output-dir build/esp32/bin examples/esp32/AgenticUART
```

燒錄前先備份整顆 Flash，核對檔案大小及雜湊。備份可能包含裝置的私有設定，請限制檔案權限並避免提交至版本庫。

## 實機驗證紀錄

2026-12-17 在 NVIDIA 站台透過 `ttyACM0` 驗證。連接的板子是 ESP32-D0WDQ6 v1.1，原分割表有兩個各 0x140000 位元組的應用程式槽。已核對 OTA 選擇紀錄及其 CRC，本次只將 297120 位元組的 `AgenticUART.ino.bin` 寫入作用中的第一槽，保留原有啟動程式、分割表及資料分區。板子上的分割配置與範例編譯設定不同，重新燒錄前需再次核對，不能直接套用合併映像或沿用本次偏移量。

寫入後雜湊及獨立的 `verify-flash` 均通過。實際經由 AgenticOS UART 工作階段收到晶片名稱、兩個核心、16777216 位元組 Flash，並通過 PING、隨機文字回送及心跳檢查。
