# 模型用量報表

桌面套件 `development.usage-report` 的逐筆模式接受最多 128 筆 JSON。較多資料或含其他訊息的串流，可以選「匯入日誌」。每筆對應一次獨立推論或一個回合。只貼入用量資料，避免加入對話內容、金鑰或多次累計快照。可複製 TSV 表格到試算表。

支援 [Codex 回合完成事件](https://learn.chatgpt.com/docs/non-interactive-mode) 的 `usage`、Responses 的 `response.usage`，以及 [LocalAI](https://github.com/mudler/LocalAI) 等 OpenAI 相容服務的 Chat Completions 用量欄位。並未連線到供應商，亦不讀取既有工作階段。

```sh
agenticos --usage-report '{"records":[{"input_tokens":100,"cached_input_tokens":60,"output_tokens":10},{"prompt_tokens":40,"completion_tokens":3}]}'
printf '%s\n' '{"request":"{\"records\":[{\"input_tokens\":100,\"output_tokens\":10}]}"}' | agenticos --local-tool usage_report
```

MCP 使用 `usage_report`，參數 `request` 為 JSON 字串，與直接 CLI 的輸入相同。CLI 請求上限 64 KiB，每筆輸入和輸出為非負 32 位整數。快取數已包含在輸入內，推理數也不再額外加到輸出。

上述第一個例子合計 153 tokens。第二筆缺少快取回報，所以命中率只計第一筆的 60 ÷ 100。未回報、無效或超過輸入的快取值不納入分母。明確回報 0 的紀錄仍計入分母。分母為 0 時 `cache_hit_ratio` 為 null。

## 匯入用量日誌

桌面版選「匯入日誌」後，可以選擇本機 JSONL、SSE 或 gzip 檔案，也可以貼上文字。選檔時逐塊讀取，支援取消。若瀏覽器沒有 gzip 解壓縮功能，可使用未壓縮的日誌或下方 CLI。結果只保留各模型的統計資料，切換回「返回逐筆」就能繼續編輯原本的紀錄。費率可在讀完後調整，無須重讀檔案。貼上時文字本身會占用記憶體，大型資料建議選檔或用 CLI。

Mac 版在「本機工具 → Agent 與分析 → 用量報表」選「分析用量日誌」。會套用表單中的費率、預算、視窗大小和預留輸出，另開模型分組報表，不會合併或修改表單中的逐筆紀錄。若資料沒有視窗資訊，請留空視窗大小與預留輸出，或指定實際視窗大小。

### 選擇統計來源

在桌面版的匯入區或 Mac 版「分析用量日誌」旁選擇來源。CLI 和本機 MCP 使用相同的 `event_format`。每次匯入只選一種，避免重複加總不同層次的用量。

- `mixed` 為預設值，按逐次推論統計，不讀取 `turn.completed`。如果同一串流的多個中途片段都有用量，請改用串流結尾。
- `codex_exec` 只計 [Codex CLI 的完成回合](https://github.com/openai/codex/blob/main/codex-rs/exec/src/event_processor_with_jsonl_output.rs#L697-L755)。每個 `turn.completed` 各算一筆，數字相同也保留。失敗回合列入略過數，若有失敗會另列 `stream.failed_turns`。回合可能包含多次推論，因此不計單次預檢和上下文餘量。Mac 版會保留原表單設定，這次匯入不套用視窗或預留輸出。CLI 和 MCP 請省略 `context_window` 與 `reserve_output`。若沒有模型名稱，請用未指定模型的預設費率試算。
- `chat_trailer` 只計 [LocalAI 在串流結尾送出的用量](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openai/chat.go#L940-L976)。適用於請求有設定 `stream_options.include_usage` 的聊天串流。事件的 `object` 須為 `chat.completion.chunk`、`choices` 須為空陣列，且有非空值的 `usage`。

```sh
agenticos --usage-report --events '{"event_format":"codex_exec"}' < turns.jsonl
agenticos --usage-report --events '{"event_format":"chat_trailer","group_by":"model"}' < chat.sse.gz
```

兩種指定來源都不會合併重播的完整事件。沒有符合條件的用量時，匯入會報錯。切換桌面版來源後，請重新選檔或貼上日誌。

### CLI 與 Agent

```sh
agenticos --usage-report --events '{"group_by":"model","limit":128}' < usage.jsonl.gz
printf '%s\n' 'data: {"usage":{"prompt_tokens":40,"completion_tokens":6}}' 'data: [DONE]' |
  agenticos --usage-report --events
```

第二個例子會得到 46 個 token。標準輸入也能接管線，無須預先解壓縮或建立暫存檔。CLI 支援串接多個 gzip 區段，原始日誌之間需有換行。瀏覽器請選單一 gzip 檔。讀取到結尾才會輸出 JSON。遇到格式錯誤、用量欄位不完整或 gzip 損毀時整次失敗。錯誤行號由 1 起算。Mac 版也可以把 `agenticos` 換成 App 內的 `Contents/MacOS/AgenticOS`。

MCP 工具 `usage_report` 與 `--local-tool usage_report` 共用相同參數。`request` 內的 `events` 為換行分隔的文字，與 `records` 擇一。以下為工具引數。

```json
{"request":"{\"events\":\"{\\\"model\\\":\\\"A\\\",\\\"usage\\\":{\\\"prompt_tokens\\\":9,\\\"completion_tokens\\\":3}}\\n{\\\"model\\\":\\\"B\\\",\\\"input_tokens\\\":20,\\\"output_tokens\\\":7}\",\"group_by\":\"model\"}"}
```

MCP 只接收傳入的文字，不提供主機檔案路徑或任意讀檔功能。請先移除對話、工具參數、個人資料與金鑰。模型名稱會顯示於分組結果。含 `events` 的 JSON 請求總長仍受 64 KiB 和各連線既有上限限制。大型日誌可透過本機 CLI 的標準輸入交付，選項 JSON 單獨計算 64 KiB。

### 如何計數

- 支援 UTF-8、LF 或 CRLF。SSE 每個 `data:` 行須有一份完整 JSON。空行、註解、`event:`、`id:`、`retry:` 和 `[DONE]` 不算事件。輸出中 `stream.events = records + stream.skipped + stream.duplicates`。
- [LocalAI 的串流回覆](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openai/chat.go)可用 `stream_options.include_usage` 取得結尾用量。沒有用量的片段會略過。支援獨立用量、頂層 `usage` 及 Responses 的 `response.completed`、`response.incomplete` 內的 `response.usage`。
- [Codex App Server](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/typescript/v2/ThreadTokenUsage.ts) 的 `thread/tokenUsage/updated` 使用 `params.tokenUsage.last`。執行日誌裡的 `token_count` 使用 `info.last_token_usage`，支援 `event_msg` 外層。遇到 `turn_context` 時使用其模型名稱，`session_meta` 會重設當前日誌的模型及累計基準。
- 依[單次與累計用量的區別](https://github.com/openai/symphony/blob/main/elixir/docs/token_accounting.md)，同一執行緒連續兩份有效快照的累計輸入、輸出都相同時只計一次。相同的單次用量若累計值已增加，仍各計一次。沒有累計值時不推斷重複。缺少執行緒 ID 的 App Server 事件共用一個序列。請勿混合記錄同一推論的不同來源、重播整段歷史或交錯多個無識別碼的日誌。
- 預設事件模式略過整回合總量及沒有單次用量的事件。只有獨立回合結果時，也可用逐筆 `records` 模式。被截斷或漏掉的事件無法由其他快照推算回來。
- 每行最多 8 MiB，最多一百萬筆有效用量。分組時最多 128 組，包含未標示模型。最多追蹤 128 個有累計數字的序列。事件模式每頁最多 128 組，預設 20。保留費用上下限、預算、快取、推理及預檢統計，改以 `context.exceeded_count`、`cost.unpriced_count` 和 `cost.unknown_cache_count` 提供筆數，不回傳個別索引或 `comparison_rows`。

可用 `python3 -B tests/usage_events_smoke.py target/release/agenticos --codex` 驗證 CLI、一般 MCP、按需工具和隔離的 Codex App Server。瀏覽器測試使用 `node tests/usage_events_smoke.cjs target/release/agenticos`，需有 Playwright、Chromium 與 WebKit。

## 推理用量

「推理占輸出」只使用有回報推理量的輸出作分母。報表顯示回報筆數、推理量和對應的輸出量。表格內的「—」代表未回報或讀值不合理。複製至試算表時這些欄位留空。推理 token 已包含在輸出內。

```sh
agenticos --usage-report - <<'JSON'
{"records":[
  {"tokenUsage":{"last":{"inputTokens":1200,"cachedInputTokens":960,"outputTokens":240,"reasoningOutputTokens":120}}},
  {"usage":{"prompt_tokens":600,"prompt_tokens_details":{"cached_tokens":300},"completion_tokens":180,"completion_tokens_details":{"reasoning_tokens":48}}},
  {"input_tokens":800,"output_tokens":120}
]}
JSON
```

三筆共 3,140 tokens。前兩筆回報了推理量，`reasoning_reports` 為 2，`reasoning_tokens` 為 168，`reasoning_base_tokens` 為 420，`reasoning_ratio` 為 0.4。分母為零時比率是 `null`。所有回合均無有效讀值時，推理量也是 `null`。

- [Codex App Server 用量通知](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/json/v2/ThreadTokenUsageUpdatedNotification.json) 可貼入 `tokenUsage.last` 所在的通知物件或含 `params` 的通知。只讀取單次的 `last`，忽略累計的 `total`。同一次用量請只貼一次，報表不會推測兩次相同的讀值是否重複。
- Responses 讀取 `output_tokens_details.reasoning_tokens`，Chat Completions 讀取 `completion_tokens_details.reasoning_tokens`。沒有這項細節時也支援 `reasoning_output_tokens`。[LocalAI 的相容回應](https://github.com/mudler/LocalAI/blob/master/core/schema/openai.go) 即使只提供輸入及輸出也能統計總量。

## 桌面對話和背景計畫

「使用量」的最近回覆和對話累計，以及「計畫」的模型用量頁，會在供應商回報時顯示輸出和推理數量。括號內為有讀值的回合數與總回合數。執行 `agenticos --conversation-context --json`，可在 `last_reply_usage.output` 和 `conversation_usage.output` 查看統計，計畫狀態可查看 `model_usage.output`。未回報輸出的歷史資料保留原狀。只記錄數值，沒有保存推理原文。這些統計不會自動匯入上面的手動報表。

## 按模型分組

在桌面勾選「按模型分組」，即可依總 token 數由高到低排列，細條顯示各模型占全部用量的比例。同量時依首次出現順序排列。複製表格會使用目前的檢視，分組模式下會保護可能被試算表當成公式的模型名稱。

```sh
agenticos --usage-report - <<'JSON'
{"group_by":"model","limit":1,"records":[
  {"model":"agent-a","input_tokens":100,"output_tokens":20,"cached_input_tokens":50},
  {"response":{"model":"local-b","usage":{"input_tokens":60,"output_tokens":10}}},
  {"model":"agent-a","input_tokens":30,"output_tokens":5}
]}
JSON
```

本例共有 225 tokens。第一頁的 `items[0]` 是 agent-a，共 155 tokens，命中率 50%。第二次請求保留原始資料並帶入 `"offset":1` 即可取得 local-b。每頁都有相同的整體統計，請勿跨頁加總。每組使用各自有回報的資料計算比率。

- 先讀取 `model`，缺少或為 null 時讀取 `response.model`。名稱最多 128 個 UTF-8 位元組，不接受控制字元。去除前後空白後區分大小寫。空白或缺少名稱歸入「未標示」，回傳 `model:null`。
- CLI 和 MCP 僅在指定 `group_by` 時回傳模型名稱。`groups` 是總組數，`offset` 從 0 開始，`limit` 預設 20，範圍 1 至 50。`next_offset` 為 null 時結束。
- 在本機流程的 `usage_report` 步驟加入 `"collect":{"pointer":"/items","each":"/model","metadata":{"total":"/total_tokens"},"max_pages":4}`，即可跨頁收集模型名稱，並在 `metadata.total` 取得整體用量。依模型數量調整頁數或每頁組數。

## 比較各模型的上下文餘量

Mac App 的「本機工具」→「用量報表」可輸入共用的視窗大小，或輸入 `auto` 並在明細逐筆填寫視窗大小。選「按模型分組」可查看每個模型的最小餘量。負數代表超額，超額索引從 0 起算，對應原始輸入順序，翻頁和排名不會改變索引。視窗留空時只統計用量。原始 JSON 模式可直接使用下例。

```sh
agenticos --usage-report - <<'JSON'
{"group_by":"model","context_window":"auto","reserve_output":256,"records":[
  {"model":"agent-a","type":"event_msg","payload":{"type":"token_count","info":{"model_context_window":4096,"last_token_usage":{"input_tokens":3900,"cached_input_tokens":1950,"output_tokens":180,"reasoning_output_tokens":90}}}},
  {"model":"local-b","context_size":2048,"usage":{"prompt_tokens":1200,"completion_tokens":320}}
]}
JSON
```

每次所需空間等於輸入加上實際輸出與預留輸出中的較大值。第一筆需要 4,156 tokens，超出 60，第二筆剩 528。每個分組的 `context.peak_required` 取需求最大值，`context.minimum_remaining` 取餘量最小值。使用不同的視窗大小時，兩者可能來自不同紀錄。

[Codex 的用量事件](https://github.com/openai/codex/blob/main/codex-rs/protocol/src/protocol.rs) 可直接提供 `type: token_count` 或包在 `event_msg.payload`。只取 `info.last_token_usage`，忽略 `total_token_usage`。請只提供每次推論的一筆用量，重複快照會各算一次。缺少當次讀值時報表會標示錯誤。[LocalAI 的用量欄位](https://github.com/mudler/LocalAI/blob/master/core/schema/openai.go) 可保留在 `usage` 內，使用 `auto` 時另在該筆頂層提供 `context_size`。請勿貼入整個對話檔。

## 核對預檢與實際輸入量

把[本機對話分詞](../../docs/local-ai/tokens.md)的 count 存在同一回合的 `preflight_tokens`。此欄只接受 0 到 4,294,967,295 的整數。省略或設為 null 時保留原有統計，跳過該筆核對。請勿把預留輸出或累計輸入填入此欄。

桌面按「預檢範例」查看資料格式。取消勾選「輸入量核對」即可切回用量明細。「按模型分組」沿用總用量排序。Mac 原生工具在用量報表逐列填入「預檢輸入 Token」。兩邊都能離線核對，無須貼出對話原文。

```sh
agenticos --usage-report - <<'JSON'
{"records":[
  {"model":"local","preflight_tokens":248,"usage":{"prompt_tokens":248,"completion_tokens":18}},
  {"model":"local","preflight_tokens":385,"usage":{"prompt_tokens":393,"completion_tokens":21}},
  {"model":"local","input_tokens":90,"output_tokens":12}
]}
JSON
```

上述三筆只有兩筆可核對，實際輸入 641、預檢 633，低估一筆。正差額代表實際用量較大。CLI、MCP 的 `usage_report` 回傳 preflight，包含 checked、estimated、actual、delta、underestimated、overestimated 及 max_absolute_delta。沒有可核對的資料時省略 preflight。未分組時 comparison_rows 每列依序為原始紀錄索引、預檢、實際輸入及差額。JSON 和 Mac 索引從 0 起，網頁表格顯示從 1 起的紀錄編號。分組後各模型分別統計，沒有預檢的模型仍列出，總計不受分頁影響。

## 費用試算與預算

在桌面開啟「模型用量報表」，貼入逐筆用量或按「載入範例」，再展開「費用試算」。使用同一幣別填寫每百萬 Token 的輸入與輸出單價。若快取命中另有費率，請一併填寫。可填總預算，或在「按模型設定費率」內覆寫個別模型的單價。按「套用費率」即可顯示費用上下限。

- 開啟「按模型分組」可比較模型，關閉後可查看每筆費用。使用「複製表格」可將用量與上下限一起貼入試算表。「輸入量核對」開啟時維持原核對表，費用摘要仍包含全部紀錄。
- 編輯費率會先移除舊估算，再次套用後更新。調整用量時會用已套用的費率重算。「清除費率」保留用量，「清除」同時移除費率與用量。
- 在 Mac 原生「本機工具」選「用量報表」，「每百萬 Token 費率」可貼入下方範例中 `rates` 的整個陣列。總預算另填在表單內。
- 費率與預算都由使用者輸入。工具不連線查價、不讀帳單，也不會停止推論。估算僅包括輸入、讀取快取和輸出。未獨立計價的快取寫入沿用一般輸入費率。分級計價、固定費、電力、稅額及匯率需另行處理。

### CLI 與本機 MCP

下例使用自訂示範費率。CLI 使用 `--usage-report`。MCP 呼叫 `usage_report` 時，把整份 JSON 編碼成 `request` 字串。也可透過 `agenticos.call` 按需呼叫同一工具。

```sh
agenticos --usage-report - <<'JSON'
{
  "group_by": "model",
  "budget": "0.007",
  "rates": [
    {"input":"2","cached":"0.5","output":"8"},
    {"model":"local-test","input":"0","output":"0"}
  ],
  "records": [
    {"model":"agent-a","params":{"tokenUsage":{"last":{"inputTokens":1200,"cachedInputTokens":960,"outputTokens":240,"reasoningOutputTokens":120}}}},
    {"model":"local-b","usage":{"prompt_tokens":600,"prompt_tokens_details":{"cached_tokens":300},"completion_tokens":180}},
    {"model":"agent-a","input_tokens":800,"output_tokens":120},
    {"model":"local-test","input_tokens":500,"output_tokens":30}
  ]
}
JSON
```

`rates` 可省略，省略時結果維持原有格式。啟用計價時提供 1 至 129 組費率。每組必填 `input` 和 `output`，可選 `cached`，未填時與 `input` 同價。省略 `model` 代表預設費率，指定名稱則按去除前後空白後的名稱精確配對，區分大小寫。模型與預設費率都不能重複。費率和 `budget` 均為非負十進位字串，整數最多九位，小數最多六位，使用半形小數點。內部採定點數累加，金額以字串回傳，保留至多十二位小數。

`cost` 包含下列欄位。啟用分組時每個 `items` 項目也有自己的 `cost`，預算只比較整份資料，分頁不改變總額。索引以原始 `records` 從 0 起算。

| 欄位 | 意義 |
| --- | --- |
| `priced` | 找到費率的紀錄筆數，含明確指定零費率的紀錄 |
| `unpriced` | 無對應費率且未指定預設費率的紀錄索引 |
| `unknown_cache` | 缺少有效快取量且足以改變費用的紀錄索引 |
| `minimum` | 最低可能費用，含缺費率紀錄時只累計已知下限 |
| `maximum` | 最高可能費用，缺少任何一筆費率時為 `null` |
| `budget`、`status` | 有總預算時回傳。下限超過預算為 `over`，已知上限不超過預算為 `within`，其餘為 `uncertain` |

第一筆依 [Codex App Server 的單次與累計用量欄位](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/json/v2/ThreadTokenUsageUpdatedNotification.json) 只讀取 `last`。第二筆使用 [LocalAI 的用量欄位](https://github.com/mudler/LocalAI/blob/master/core/schema/openai.go)。已知快取量時，先從總輸入扣除快取量，再將兩者按各自費率計價，輸出只計一次。第三筆沒有回報快取量，分別以全部命中與完全未命中求出上下限。第四筆套用零費率。合計範圍是 0.00643 至 0.00763，`unknown_cache` 為 `[2]`，預算介於上下限，故顯示「尚無法判定」。
