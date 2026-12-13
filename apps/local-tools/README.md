# 本機工具與全系統 MCP

在應用程式庫的「生產力」開啟文字統計，在「開發」開啟時間戳轉換，在「工具程式」開啟單位換算。三個工具都在本機運算。

## 終端機與 Agent

```sh
agenticos --local-tool --list
agenticos --local-tool text_stats '{"text":"春天來了\n\nHello world"}'
agenticos --local-tool timestamp_convert '{"from":"rfc3339","text":"2026-12-13T08:00:00+08:00"}'
agenticos --local-tool calculate '{"expression":"convert(2,GiB,MiB)"}'
agenticos --local-tool desktop.list_apps '{}'
agenticos --local-tool system.uname '{}'
```

文字統計以 Unicode 碼位計數，詞以空白分隔，空白行分隔段落。時間接受 s、ms 整數或含時區的 RFC 3339，精度到毫秒。換算支援長度、質量、體積、時間、資料大小、面積、速度及溫度。

## 接入 MCP

在支援標準輸入輸出的 MCP 用戶端登錄下列伺服器。請使用一般桌面帳號，只連接受信任的用戶端。工具會以目前帳號的權限執行，可以變更檔案、應用程式和系統狀態，請在用戶端設定操作確認。

```json
{"mcpServers":{"agenticos":{"command":"agenticos","args":["--mcp"]}}}
```

服務透過標準輸入輸出逐行交換 JSON-RPC，不開啟網路埠。每行最多 256 KiB，工具參數都是字串。先完成 initialize 與 notifications/initialized，再用 tools/list 取得當前可用工具及參數，以 tools/call 呼叫。CLI 工具保留原名，例如 table_query 和 json_tools。已解鎖的 Linux 桌面會提供 desktop.* 與核心公告的 system.*。桌面及核心請求沿用桌面控制通道，序列化後上限為 4196 位元組，超時未確認時請先查閱工具紀錄，避免重複操作。大型結果可依回傳的 call_id 和位移使用 desktop.read_tool_result 續讀。工作階段限定的互動提問由桌面助理處理。
