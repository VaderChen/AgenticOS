# 分批規劃與模型上下文檢查

四個桌面入口共用分批規則與本機 MCP 工具 `batch_plan`。在每行輸入名稱、空格、正整數。名稱可以有空格。切換分配方式會即時更新結果，按「複製 JSON」可交給 Agent 檢查。各項數值須使用相同單位。

| 桌面入口 | App ID | 每批上限 | 每批預留 |
|---|---|---|---|
| 會議議程分場 | `office.agenda` | 場次分鐘數 | 開場與休息時間 |
| 備份分卷規劃 | `utilities.backup-volumes` | 每卷容量 MiB | 檔案系統及索引空間 |
| 行李分裝 | `utilities.packing` | 每件行李的重量上限，單位為克 | 空箱重量 |
| 模型上下文分批 | `development.context-plan` | 模型視窗 token 數 | 固定提示、工具定義和預計輸出 |

這些工具只產生計畫。「備份分卷規劃」不讀寫檔案。要依實際檔案大小建立 ZIP，請用[壓縮檔管理員的分卷備份](../apps/archive/README.md#建立可獨立還原的分卷備份)，或透過本機 MCP 依序呼叫 `host_archive_volume_plan`、`host_archive_volumes`。行李分裝不估算體積。模型規劃需要自行提供 token 數，請將有相依關係的提示與回覆合成一項。若需要保留前文，請把前文也計入預留量。

## CLI 與 Agent

以下兩種呼叫都將議程分成兩場，第一場剩餘 10 分鐘，第二場剩餘 30 分鐘。

```sh
agenticos --batch-plan '{"capacity":60,"reserve":10,"items":[{"name":"回顧","size":15},{"name":"提案","size":25},{"name":"示範","size":20}]}'
agenticos --local-tool batch_plan '{"request":"{\"capacity\":60,\"reserve\":10,\"items\":[{\"name\":\"回顧\",\"size\":15},{\"name\":\"提案\",\"size\":25},{\"name\":\"示範\",\"size\":20}]}"}'
```

`strategy` 預設為 `ordered`，依輸入順序排入當前批次，放不下就開始下一批。`compact` 會先放大項目，優先填滿最接近上限且能容納該項的批次，不保證得到最少批次。最多 256 項，名稱 1 至 100 個字元，上限和每項數值為 1 至 10¹² 的整數，預留量預設為零且須小於上限。

先檢查 `complete`。若為 false，請處理 `oversized` 內無法單獨放入的項目。每項的 `index` 對應原始輸入，從 0 起算。`used` 只計已安排項目，`remaining` 已扣除預留量。

## 模型用量檢查

`usage_report` 的 `context_window` 可指定統一視窗大小，或用 `auto` 逐筆讀取 [Codex App Server 事件](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/json/v2/ThreadTokenUsageUpdatedNotification.json) 的 `tokenUsage.modelContextWindow`。相容 API 的用量紀錄可在最外層附上 [LocalAI 模型設定](https://github.com/mudler/LocalAI/blob/master/core/config/model_config.go) 的 `context_size`。自動模式缺少視窗值時會指出行號。未指定視窗時，保留原本的用量報表格式。

```sh
agenticos --usage-report '{"context_window":"auto","reserve_output":1024,"records":[{"context_size":4096,"usage":{"prompt_tokens":3300,"completion_tokens":50}},{"params":{"tokenUsage":{"modelContextWindow":8192,"last":{"inputTokens":6200,"outputTokens":300}}}}]}'
```

每筆需求為輸入加上實際輸出和預留輸出中的較大值。快取與推理用量不重複加總。範例第一筆超額 228 tokens，第二筆餘量為 968 tokens，因此 `context.exceeded` 為 `[0]`，`minimum_remaining` 為 -228。這項檢查不會壓縮對話或送出推論請求。

## 回歸測試

安裝 Playwright 與對應的 Chromium、WebKit 後執行 `node tests/batch_plan_smoke.cjs target/debug/agenticos`。可用 `CHROMIUM_PATH` 與 `WEBKIT_PATH` 指定瀏覽器路徑。
