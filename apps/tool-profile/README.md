# 工具效能

在應用程式庫的「開發」開啟「工具效能」。這份報表預設依工具的累計耗時排名，適合找出總等待成本較高、偶爾特別慢或經常失敗的工具。

## 查看對話

原裝桌面套件開窗時，若目前對話有已存檔的工具紀錄，可按「對話快照」載入摘要。要更新快照，請關閉後重新開啟。快照會略過查詢工具紀錄的操作，僅提供可見工具名稱、命名空間、狀態計數和時間統計。沒有對話內容、參數、檔案位置或結果原文。臨時對話與已替換內容的套件沒有這個按鈕。

要查看特定範圍，可執行下列命令，展開「工具紀錄」，貼入其中一次的輸出。第一行查最近的提問，第二行只查名稱符合的失敗紀錄。兩者都涵蓋符合條件的全部已記錄項目。

```sh
agenticos --tool-log --latest-question --profile-json
agenticos --tool-log --state failed --name cli.table_query --profile-json
```

Agent 在對話中可用 `list_tool_results`。工具名稱參數沿用原有篩選，留空會包含所有工具。游標用 `turn:profile` 查目前提問與接續回合，用 `latest:profile` 查最近已存檔的提問，用 `profile` 查整個已存檔的對話。也可以用 `failed:latest:profile` 只看失敗項目。這項查詢沿用原有對話與存取範圍。

## 離線分析與本機 MCP

可貼入一份 JSON 陣列、單筆事件、`--tool-log --json` 或 `list_tool_results` 的清單。一般清單可能分頁，只會計算貼入的項目。若清單標示還有其他頁，畫面會提醒，輸出的 `partial` 為真。要分享資料，建議使用上面的 `--profile-json`，避免分享清單中的檔案路徑或紀錄參照。

```sh
agenticos --tool-profile - <<'JSON'
{"entries":[
  {"namespace":"cli","name":"table_query","status":"returned","duration_ms":42},
  {"namespace":"cli","name":"table_query","status":"failed","duration_ms":105},
  {"namespace":"desktop","name":"open_app","status":"not_dispatched"}
]}
JSON

agenticos --local-tool tool_profile '{"request":"[{\"name\":\"table_query\",\"status\":\"returned\",\"duration_ms\":42}]"}'
```

本機 MCP 的 `tool_profile` 接受 JSON 字串參數 `request`，與 `--tool-profile` 共用分析程式。整份請求最多 64 KiB，每組最多 512 筆。只處理提供的資料。單組分析的結果可直接貼回桌面查看。範例中前兩次有計時，累計 147 毫秒，中位數 42 毫秒，P95 為 105 毫秒。

也可以把下列來源放在同一組陣列。請先篩選事件，保留必要欄位即可。同一次呼叫請勿重複匯入。

- [Codex App Server 的工具項目](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/typescript/v2/ThreadItem.ts) 支援 `item/completed` 中的 `mcpToolCall`。依伺服器與工具名稱分組，讀取 `durationMs`。失敗狀態、非空錯誤或結果明確標示錯誤會計為失敗。
- [LocalAI 的 Chat Completions 回覆](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openai/chat.go) 支援非串流的 `choices[].message.tool_calls[]`。每個函式要求計為一筆 `requested`，沒有執行狀態和耗時。串流回應請用下方的整段匯入方式。

## 比較兩組紀錄

在桌面按「比較兩組」，把修改前的紀錄貼入「基準」，修改後的紀錄貼入「本次」。按「比較範例」可試看，按「對調」可反轉比較方向。在 Mac App 的「工具效能」表單，填寫本次項目明細或串流，再將舊紀錄貼到「比較基準」。清空基準就會回到單組分析。

兩組都要用原始紀錄。對話快照和已彙整的排行可能省略部分工具，不能用來還原完整差異。比較兩段時間時，建議使用相同工作量，並檢查兩邊的計時筆數。如果任一來源有分頁或串流未完成，報表會標示部分紀錄，增減只反映已匯入的樣本。

```sh
agenticos --tool-profile - <<'JSON'
{
  "rank_by": "duration",
  "baseline": [
    {"namespace":"cli","name":"table_query","status":"returned","duration_ms":60},
    {"namespace":"cli","name":"table_query","status":"returned","duration_ms":90}
  ],
  "entries": [
    {"namespace":"cli","name":"table_query","status":"returned","duration_ms":78},
    {"namespace":"cli","name":"table_query","status":"failed","duration_ms":480}
  ]
}
JSON
```

範例的累計耗時由 150 增至 558 毫秒，增幅為 408 毫秒，P95 增加 390 毫秒，失敗多 1 次。本機 MCP 可把同一份 JSON 序列化成字串，傳入 `tool_profile` 的 `request`。本次可用 `entries` 或 `stream`，基準 `baseline` 可用陣列、含 `entries` 或 `stream` 的物件，也可以直接放入 JSON、Codex JSONL 或 LocalAI SSE 字串。

- 報表格式為 `agenticos.tool-comparison.v1`。每種工具依命名空間、MCP 伺服器與工具名配對，依所選指標的「本次減基準」由大到小排序。可切換下方四種排行。
- 僅在單邊出現的工具會標示「僅本次」或「僅基準」。缺少的一邊以零次計算次數差。耗時差需要兩邊都有計時，否則顯示「—」，JSON 為 `null`。LocalAI 只提出工具要求時，無法據此得知執行耗時。
- 先比較所有工具，再每頁列出 12 項。若 `next_offset` 有數字，將它放入原請求的 `comparison_offset` 即可取下一頁。來源清單本身的 `offset` 只用於判斷資料是否完整。「複製表格」只複製目前頁面，彙總數字則涵蓋全部已匯入的紀錄。

## 匯入串流

在「工具紀錄」下方按「Codex JSONL」或「LocalAI SSE」即可載入範例，也可直接貼上完整文字。在 Mac App 的「工具效能」表單貼入串流後，會暫時收起項目明細。清空串流欄位就能繼續編輯原本的明細。兩種輸入不會混算。

請先移除敏感資料。分析只在本機進行，匯入內容不會觸發任何工具執行。結果會包含伺服器與工具名稱，沒有對話識別碼、函式參數、回覆原文。若要分享統計，請用「複製表格」。Mac 的「複製 MCP 呼叫」會包含輸入的資料。

### Codex App Server

每行放一則 JSON 通知。依 [開始通知](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/typescript/v2/ItemStartedNotification.ts) 的 `threadId`、`turnId` 及 [工具項目](https://github.com/openai/codex/blob/main/codex-rs/app-server-protocol/schema/typescript/v2/ThreadItem.ts) 的 `id` 配對。只計入 `mcpToolCall`。相同的完成通知重送只算一次，後到的開始通知也不會蓋掉結果。若同一筆呼叫的名稱、伺服器或結算資料互相矛盾，整份匯入會被拒絕。

```sh
agenticos --tool-profile - <<'JSONL'
{"method":"item/started","params":{"threadId":"demo","turnId":"1","item":{"type":"mcpToolCall","id":"a","server":"files","tool":"read","status":"inProgress"}}}
{"method":"item/completed","params":{"threadId":"demo","turnId":"1","item":{"type":"mcpToolCall","id":"a","server":"files","tool":"read","status":"completed","durationMs":42}}}
JSONL
```

以上兩則通知合計一次呼叫，耗時 42 毫秒。若只有第一行，就會顯示一筆執行中，沒有耗時且 `partial` 為真。

### LocalAI Chat Completions

每次輸入一份 [LocalAI 串流回應](https://github.com/mudler/LocalAI/blob/master/core/http/endpoints/openai/chat.go)，事件之間留一空行。依選項與工具的兩層 `index` 合併片段。以下第二筆資料延續第一筆函式要求，所以只計一次 `requested`，沒有執行耗時。

```sh
agenticos --tool-profile - <<'SSE'
data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"type":"function","function":{"name":"read","arguments":"{"}}]}}]}

data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"function":{"arguments":"}"}}]},"finish_reason":"tool_calls"}]}

data: [DONE]
SSE
```

收到結束原因但缺少 `[DONE]`，或有工具的選項因長度限制等原因中斷時，會標示部分資料。缺少函式名稱、索引、同一呼叫出現不同名稱、同時混入多份回應，或缺少結束原因和結尾標記時，會要求補齊資料。事件數不含註解與 `[DONE]`。

### 使用本機工具

`--tool-profile -` 也適用於 Mac App 內的 `Contents/MacOS/AgenticOS`。透過本機 MCP 或 Agent 使用時，把串流原文放入 `stream`，再將整個物件編碼為 `request` 字串。包含 JSON 跳脫字元在內，輸入上限為 64 KiB。合併後最多 512 筆呼叫。

下面用 Python 產生本機工具的輸入，避免手動處理多層引號。

```sh
python3 - <<'PYTHON' | agenticos --local-tool tool_profile
import json
call = {"index": 0, "function": {"name": "read"}}
choice = {"index": 0, "delta": {"tool_calls": [call]}}
stream = "data: " + json.dumps({"choices": [choice]}) + "\n\ndata: [DONE]"
print(json.dumps({"request": json.dumps({"stream": stream, "rank_by": "calls"})}))
PYTHON
```

## 切換排行

從「工具排行」旁的選單選擇累計耗時、失敗次數、呼叫次數或 P95 耗時。切換時會重新選出前 12 名，複製表格也會沿用畫面順序。若設定失敗排行，沒有計時的失敗仍會計入。要只看失敗紀錄，請搭配 `--state failed`。

| 指標 | `rank_by` 或 `--rank-by` | `list_tool_results` 最近一次提問的游標 |
| --- | --- | --- |
| 累計耗時 | `duration` | `latest:profile` |
| 失敗次數 | `failures` | `latest:profile-failures` |
| 呼叫次數 | `calls` | `latest:profile-calls` |
| P95 耗時 | `p95` | `latest:profile-p95` |

```sh
agenticos --tool-log --latest-question --profile-json --rank-by failures
agenticos --tool-profile '{"rank_by":"p95","entries":[{"name":"read","status":"returned","duration_ms":37},{"name":"search","status":"failed","duration_ms":121}]}'
```

本機 MCP 的 `tool_profile` 可將第二個範例的 JSON 字串放入 `request`。傳入 `entries` 或 `stream` 時可指定 `rank_by`。若是分頁清單，排行只涵蓋已提供的紀錄。

對話快照只保留四種排行中至少上榜一次的工具摘要，同一工具只保留一次。若貼入的摘要涵蓋超過 12 種工具，卻只有單一排行的前 12 名，選單會鎖定。此時可改貼完整事件清單，或以其他排序重新產生摘要。

## 解讀數字

- 同名工具依命名空間分開。依所選指標由高到低顯示前 12 項，平手依累計耗時、已計時筆數、總筆數和識別碼排序。摘要與長條的分母涵蓋所有工具，包括未上榜項目。
- 有時間的回傳、已驗證、失敗和結果未確認項目都納入計時。執行中、未送出、只提出要求及時間缺漏的項目不納入。實測 0 毫秒仍計入。沒有時間讀值時百分位數為 null。
- 時間採非負 32 位整數毫秒，由小到大取第 ⌈筆數 × 百分比⌉ 筆。可能同時執行多個工具，累計值可能比實際經過的時間長。一般回傳代表收到回覆，狀態是否經過驗證另計。
- 「複製表格」可貼進試算表，輸出上榜項目、各狀態筆數及毫秒數，缺漏的時間保留空白。輸入僅留在目前視窗。
