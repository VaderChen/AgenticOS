# 對話上下文與自動摘要

當長對話超出原文可用的空間時，可以讓系統先用目前的模型整理較早的問答。自動摘要預設關閉。開啟後會產生額外的模型請求，若使用線上模型，較早的對話和已存摘要也可能送到該服務。更換模型或服務前，請先確認能否將既有對話交給新服務處理。

## 在桌面操作

- 在 Linux 桌面打開該對話的選單，選擇「開啟自動摘要（額外用量）」。每個對話有獨立設定。
- 在 Mac App 選擇「逐輪用量」中的「自動摘要較早對話」。設定及摘要隨目前的環境保存。展開「已存摘要」就能核對內容。
- 關閉後仍會沿用已存摘要。若要停止沿用，先關閉，再按「清除摘要」。清除不會刪除原始對話。若只清除而保留開關，下次達到門檻時系統會重新摘要。
- 自動摘要只處理可見的問答，在完整回答結尾切分，最近兩次提問及其後的內容保留原文。模型實際能帶入的內容仍受分詞後的容量限制。摘要可能遺漏細節，重要決定請對照原文。

## 在 Linux 使用命令列

將 `sample` 換成對話識別碼。試算只讀取本機資料，控制指令則需要桌面程序運行。開啟後會在後續回覆前按需執行。`start` 可手動要求摘要，`reset` 只清除已存摘要。

~~~sh
agenticos --conversation-context --thread sample --json
agenticos --conversation-context --thread sample --local --compare-bytes 4096,8192,16384 --json
printf '%s' '請接續上一個步驟' | agenticos --conversation-context --thread sample --local --stdin-draft --json
agenticos --conversation-compact auto-on sample --json
agenticos --conversation-compact start sample --json
agenticos --conversation-context --thread sample --summary
agenticos --conversation-compact auto-off sample --json
agenticos --conversation-compact reset sample --json
~~~

只有加上 `--summary` 才會輸出摘要文字。`--local` 使用本機模型的對話位元組預算。Mac App 執行檔的 `--conversation-usage` 與 `--conversation-mcp` 中的 `apple_conversation_usage` 提供 `auto_compact` 和 `context_summary_bytes`。

## 用本機工具試算

`context_preview` 只計算傳入的對話 JSON，不讀取本機存檔或全局記憶，也不呼叫模型。CLI 和 MCP 都以 `request` 字串傳入 JSON。回傳值只有用量、範圍與計畫，不含原文或摘要。試算結果不代表模型實際計費的詞元數。

~~~sh
agenticos --local-tool context_preview - <<'JSON'
{"request":"{\"messages\":[{\"role\":\"user\",\"content\":\"查排程\"},{\"role\":\"assistant\",\"content\":\"週一\"}],\"draft\":\"下一步呢？\",\"budget_bytes\":12288}"}
JSON
agenticos --mcp --allow context_preview
~~~

請求上限為 64 KiB。`messages` 最多 256 則，角色為 `user` 或 `assistant`，內容限純文字。可選填 `draft`、`budget_bytes`（4096 至 65536，預設 12288）及 `checkpoint`。續用摘要時，`checkpoint.through` 從第 1 則算起，須指向一則完整回答，`checkpoint.summary` 放入原有摘要。

| `compaction_plan.status` | 意義 |
| --- | --- |
| `fits` | 目前的原文與既有摘要可放入預算。 |
| `ready` | 可以自動摘要。`first` 與 `through` 是包含兩端的原始訊息序號，`batches` 是預計增加的模型請求數。 |
| `no_history` | 保留最近兩次提問後，沒有更早的完整回答。 |
| `no_room` | 預留摘要後，近期原文或本次草稿仍超出預算。 |
| `manual` | 預計需要超過八批，可評估改用手動摘要。 |

## 比較對話容量

在「Agent 工作範本」選「比較對話容量」，可用範例或貼上與 `context_preview` 相同的對話 JSON。按「執行範本」只會試算，不會開啟自動摘要或變更對話。範本的輸入欄位上限為 32 KiB。預覽提示會顯示輸入的原文，分享畫面或複製提示前請先確認內容。

~~~sh
agenticos --local-tool --run-prompt context-review - --allow context_preview <<'JSON'
{"request":"{\"messages\":[{\"role\":\"user\",\"content\":\"查排程\"}],\"compare_bytes\":[4096,8192]}"}
JSON
~~~

`context_preview` 可選填 `compare_bytes` 陣列，命令列讀取已存對話時則加上 `--compare-bytes`。每次可指定 1 至 7 個整數，每個值介於 4096 和 65536 位元組之間。系統會加入主預算，去掉重複值並按容量排序。只有 `context-review` 範本會在省略候選清單時自動比較 4、8、12、16、32、64 KiB。直接使用工具或查詢已存對話時，省略候選清單就只回傳單次試算。

`comparison.items` 各列會重新選取可保留的原文、檢查是否沿用摘要，再計算壓縮計畫。已存對話的試算會計入當前可用的全局記憶。貼入 JSON 的試算只使用傳入的資料。兩者均按位元組計算，不含工具定義與系統提示。

- `remaining_bytes` 小於零表示即使略過較早的原文仍然超出預算。
- `omitted_range` 是略過原文的首末位置，從第 1 則開始並包含兩端。若保留了開頭和近期對話，範圍會落在中間。已存對話內有非問答紀錄時，請以 `omitted_history_messages` 為實際略過則數。
- `smallest_fit_bytes` 表示候選中無須再摘要的最小值，可能沿用舊摘要。`smallest_full_bytes` 則要求保留所有問答原文。沒有符合的候選時，對應欄位為 `null`。

## 執行限制

Linux 會先評估保留近期原文及摘要的空間。Mac App 線上模型使用約 64 KiB 的對話預算，本機模型以八則可見訊息為門檻，舊摘要在本機算一組問答。兩端每次自動摘要最多八批，整批完成才更新摘要。摘要請求不提供可執行的工具。模型有回報的摘要用量會合併到本次回覆。

設計參考 [LocalAI 的對話壓縮提案](https://github.com/mudler/LocalAI/pull/11556) 與 [Codex 的上下文壓縮實作](https://github.com/openai/codex/blob/main/codex-rs/core/src/compact.rs)。以上門檻、選單與命令是 AgenticOS 的實作。
