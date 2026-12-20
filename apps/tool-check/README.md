# Agent 工具測試台

在應用程式庫開啟「Agent 工具測試台」或使用 ID `development.tool-check`。貼上 `agenticos/checkTools` 的參數，按「查看規格」查詢欄位與選項，或按「執行預檢」檢查整批調用。輸入區支援 Ctrl / Command + Enter。一次可檢查 1 至 16 筆。

視窗只提供本機純計算工具。預設核對欄位和型別。加上 `check_values` 才會在記憶體試算並核對 `expect`，不派送桌面操作。切換視窗、鎖定螢幕或離開受信任的內建版本後，視窗通道會拒絕操作。

## 重現同一份檢查

下面的 JSON 也可以直接貼到視窗。第一個條件檢查每組至少一筆，第二個條件檢查第一組副檔名包含指定文字。

```sh
agenticos --local-tool --check-batch --strict --allow storage_report <<'JSON'
{"check_values":true,"calls":[{"name":"storage_report","arguments":{"request":"{\"data\":\"120,src/main.rs\\n80,src/lib.rs\"}"},"expect":[{"pointer":"/items","each":"/count","gt":0},{"pointer":"/items/0/name","contains":"rs"}]}]}
JSON
```

把 `gt` 設為 2 可驗證錯誤路徑。CLI 會輸出診斷並以非零狀態離開。JSON 的 `index` 與 `item_index` 從 0 起算，畫面則顯示「條件 1 第 1 列」。檢查只涵蓋工具本次回傳的資料，分頁時需另查其餘頁。

## 本機與 MCP

| 用途 | CLI | MCP 方法 |
| --- | --- | --- |
| 取得規格 | `--local-tool --describe-batch` | `agenticos/describeTools` |
| 預檢及試算 | `--local-tool --check-batch --strict` | `agenticos/checkTools` |
| 串接純計算步驟 | `--local-tool --calculate-flow` | `agenticos/calculateFlow` |

正式連線的可見工具取決於啟動時的允許及排除清單。請檢查 `schema_valid` 和啟用試算後的 `value_summary.all_valid`。詳細格式見[工具預檢說明](../../docs/mcp-preflight.md)。

## 核對輸出結構

在 `expect` 加入 `{"pointer":"/summary","schema":{"type":"object","required":["bytes"]}}`，即可檢查彙總是否含有 `bytes`。用 `each` 可核對陣列中的每一項。需要逐一查看問題欄位時，可開啟[結構化輸出檢查](../output-check/README.md)。
