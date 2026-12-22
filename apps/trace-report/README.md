# 執行時間軸

在應用程式庫的「開發」開啟「執行時間軸」（`development.trace-report`），查看哪些工作耗時、哪些執行緒同時運作，或比較同一個事件在兩次測試中的第 95 百分位數（P95）。離線分析，不會執行追蹤中的內容。Mac 也可按 ⇧⌘K，在「本機工具」選「執行時間軸」。

## 看懂桌面圖表

1. 初次開啟會載入兩份示範資料。長條的起點與長度代表相對開始時間與事件耗時。同一執行緒共用顏色，旁邊也有 T1、T2 等編號。
2. 按事件名稱展開明細，查看分類、父事件編號與深度。鍵盤可用 Tab 前往按鈕，再按 Enter 或空白鍵。第一個 Frame 的 28 毫秒中，Layout 占 6 毫秒、Paint 占 17 毫秒，Frame 自身占 5 毫秒。其他執行緒上的 Decode 和 Upload 不會從 Frame 扣除。
3. 按「P95 變慢」查看增幅達到門檻的群組。示範中 Paint 從 12 毫秒增為 21 毫秒。按名稱只看該群組，再按上方返回鍵回到群組清單。「執行緒」同樣可進入事件明細。
4. 按「匯入追蹤」，貼上本次 JSON 及選填的基準 JSON。調整門檻後按「分析」或 Command / Ctrl + Enter。可搜尋事件或分類，切換篩選，按「複製本頁 JSON」取得全表摘要與當頁資料。

時間跨度從最早事件開始算到最後事件結束。活動時間只計算至少有一筆同步事件的區間。執行緒合計將各執行緒內的重疊先合併，再跨執行緒相加，可能大於時間跨度。這些數字描述紀錄覆蓋的時間，無法單獨推斷 CPU 或 GPU 使用率。

## 資料格式與限制

- 依 [Perfetto 的 Chrome JSON 格式說明](https://perfetto.dev/docs/getting-started/other-formats) 讀取陣列或含 `traceEvents` 的物件。接受同步完整事件 `X` 或依輸入順序、同一 `pid` 與 `tid` 內成對的 `B`、`E`。每筆計時事件都要有整數 `pid`、`tid` 及非負微秒時間戳 `ts`。開始和完整事件要有 `name`，完整事件另需非負 `dur`。分類 `cat` 可省略。時間以奈秒精度取整。
- `ignored` 是略過的其他階段，例如中繼資料、瞬間事件、非同步事件與計數器。`unpaired` 是未配對的開始或結束數。至少要有一筆完整同步事件。相同起點先排結束較晚的事件，時間範圍相同時依輸入順序由外到內排列。
- 同一執行緒出現部分交錯且無法巢狀排列時，仍計入耗時與活動區間。該執行緒的 `self_us`、`parent`、`depth` 為 `null`，涉及的群組自身合計也標為未知。`ambiguous_threads` 會標出受影響的執行緒數。
- 可直接輸入帶有 `"profile":true` 的純計算流程所回傳的結果。以各步 `elapsed_us` 依序排列，不含步驟間空檔。比較時請讓兩份流程的步驟順序相同。不能拿流程和 Chrome 紀錄交叉比較。
- 檔案模式每份限 8 MiB、65,536 筆、一天跨度。名稱最多 4,096 位元組，分類最多 2,048 位元組。比對使用全文，輸出各保留前 192、96 個字元，`truncated` 表示有截短。桌面貼上每份限 8 MiB，擷取必要欄位後，合併請求仍須在 64 KiB 內。大型資料請用檔案模式。

## 命令列

```sh
agenticos --trace-report --current now.json --view threads
agenticos --trace-report --current now.json --track 1 --filter slow --slow-us 16000
agenticos --trace-report --current now.json --baseline before.json --view groups --filter regressed --increase-us 1000 --fail-on regression
agenticos --trace-report --current now.json --group 2 --redact
agenticos --local-tool --calculate-flow < profiled-flow.json | agenticos --trace-report --current -
```

本次和基準最多一份可從標準輸入讀取。`--fail-on` 可選一項條件。命中時輸出報告並回傳非零狀態。條件依完整資料判斷，不受分頁或搜尋影響。

| 條件 | 觸發情況 |
| --- | --- |
| `slow` | 本次有事件耗時達門檻，預設 16,000 微秒 |
| `regression` | 同名同分類群組的 P95 增加達門檻，預設 1,000 微秒，需有基準 |
| `missing` | 基準有本次缺少的群組，需有基準 |
| `incomplete` | 任一份資料有未配對或交錯事件 |

## 本機 Agent 與 MCP

用 `agenticos --find-tools app:development.trace-report --json` 探索，或執行 `agenticos --mcp --allow trace_report` 啟動唯讀工具。工作範本為 `trace-review`。直接呼叫 `trace_report` 時，`request` 是 JSON 字串，其中 `current` 與選填的 `baseline` 各自是 JSON 文字，工具不接受檔案路徑。範例可在終端機執行。

```sh
agenticos --local-tool trace_report - <<'JSON'
{"request":"{\"current\":\"{\\\"profile\\\":[{\\\"elapsed_us\\\":12000},{\\\"elapsed_us\\\":18000}]}\",\"filter\":\"slow\"}"}
JSON
```

| 參數 | 說明 |
| --- | --- |
| `view` | `events` 依開始時間、`groups` 依本次 P95 由高到低、`threads` 依各執行緒活動時間由高到低 |
| `filter` | `all`、`slow`。有基準時可在事件和群組檢視使用 `regressed`，在群組檢視使用 `missing` |
| `group`、`track` | 限事件檢視，使用先前查出的編號。換資料後重新查詢 |
| `slow_us`、`increase_us` | 門檻為 1 至 86,400,000,000 的整數，單位為微秒 |
| `query`、`redact` | 可搜尋名稱與分類。隱藏名稱或依執行緒檢視時不提供搜尋 |
| `offset`、`limit` | 從 0 起算，每頁 1 至 20 筆，預設 12。長名稱可能縮短當頁，依 `next_offset` 續查至 `null` |

P95 將完整耗時從小到大排列，取樣本數乘 0.95 後向上取整的名次。筆數少時 P95 可能等於最大值。請同時核對樣本數與工作內容，避免把工作量的變化誤認成效能退步。

事件名稱及分類可能含有路徑、使用者名稱或其他敏感資料。請先移除敏感內容。桌面網頁送出前會略去事件參數和流程輸出。CLI、原生表單與 MCP 會收到你提供的完整輸入。`redact` 只隱藏報表中的名稱和分類，複製原始 MCP 呼叫仍會包含輸入。
