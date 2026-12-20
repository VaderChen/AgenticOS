# 網路效能分析

在應用程式庫的「開發」分類開啟「網路效能分析」（`development.har-report`）。使用瀏覽器開發者工具匯出的 HAR 紀錄，對照兩次測試中哪些請求變慢、哪些回應失敗。分析器只讀取提供的文字，不連線、重播請求或執行其中的內容。

## 從桌面檢視

1. 初次開啟會顯示示範資料。按「匯入 HAR」，貼入本次的 HAR JSON。若要比較兩次測試，也貼入基準報告。
2. 設定慢請求與 P95 增幅的毫秒門檻，按「分析」。焦點在輸入區時也可按 Command 或 Ctrl 加 Enter。
3. 點「失敗」查看網路錯誤或 HTTP 4xx、5xx。選擇「AI 與 MCP」可只看符合特定 API 路徑的請求。按左側端點名稱可展開計時與回應本文大小。重複出現的端點編號代表同一方法、來源及路徑。
4. 切到「端點比較」，查看各端點的 P95 和變化量。時間旁的括號是有計時的筆數與全部筆數。「P95 變慢」會顯示增加量達門檻的端點。點端點可查看本次對應的每筆請求。
5. 「複製本頁 JSON」包含完整摘要及目前頁的明細。「對調」可交換兩份已輸入的報告。查看示範不會刪除已貼入的資料。要移除輸入，請在匯入區按「清除」。

### 敏感資料

原始 HAR 可能有登入資料、Cookie、提示詞、回覆與私人路徑。請先移除敏感欄位，避免把原始紀錄貼到對話、公開紀錄或命令列參數。桌面網頁會先挑選必要欄位，移除 URL 內的帳密、查詢參數與片段，再經本機通道傳送。輸入區仍保有原文。Mac 原生表單、CLI 和 MCP 收到的是呼叫端提供的完整輸入。

報表不回傳標頭、Cookie、請求本文或回應原文。主機與路徑預設隱藏。勾選顯示後，複製結果也會包含主機與路徑，路徑可能有帳號或識別碼。路徑最多顯示 384 個字元，`truncated` 指出是否縮短。端點比對仍用完整路徑。使用通用工具的「複製 MCP 呼叫」時會包含輸入參數，分享前務必檢查。

## 命令列與自動測試

以下命令讀取本機檔案。檔案各限 8 MiB，每份最多 32,768 筆。可讓其中一個檔名為 `-`，改從標準輸入讀取原始 HAR。

```sh
agenticos --har-report --current current.har --filter failed
agenticos --har-report --current current.har --baseline before.har --view endpoints --filter regressed --increase-ms 120 --fail-on regression
agenticos --har-report --current current.har --filter ai --slow-ms 1500 --fail-on slow
agenticos --har-report --current current.har --endpoint 2 --offset 0 --limit 10
```

`--fail-on` 接受一項條件。命中時先輸出報告，再以非零狀態結束。條件依完整摘要判斷，不受篩選、搜尋或分頁影響。

| 條件 | 意義 |
|---|---|
| `failure` | 至少一次請求失敗 |
| `slow` | 至少一次耗時達到慢請求門檻，預設 1,000 毫秒 |
| `regression` | 端點 P95 比基準增加至少指定毫秒數，預設 100 毫秒，需有基準 |
| `missing` | 基準中的端點未出現在本次紀錄，需有基準 |

## Agent 與本機 MCP

`har_report` 是本機唯讀工具，接受 `request` 字串。可用 `agenticos --find-tools app:development.har-report --json` 查詢，也可透過 `agenticos --mcp --allow har_report` 或按需模式使用。工作範本名稱是 `har-review`。Mac App 提供相同命令與原生「本機工具」表單。

以下範例將 HAR 包成 JSON，分別由報表指令、工具及範本分析。需要 jq。使用 MCP 時只送入已移除敏感內容的資料。

```sh
jq -n --rawfile current current.har '{current:$current,view:"endpoints",filter:"ai"}' |
  agenticos --har-report -
jq -n --rawfile current current.har '{request:({current:$current}|tojson)}' |
  agenticos --local-tool har_report -
jq -n --rawfile current current.har '{request:({current:$current}|tojson)}' |
  agenticos --local-tool --run-prompt har-review - --allow har_report
```

| 欄位 | 說明 |
|---|---|
| `current`、`baseline` | 本次與選填的基準 HAR 文字，最外層應有 `log.entries` 陣列 |
| `view` | `requests` 依本次開始時間排序，或 `endpoints` 依本次 P95 由高到低排序 |
| `filter` | `all`、`failed`、`slow`、`ai`、`regressed` 或 `missing`。後兩者需要基準，最後一項限端點檢視 |
| `endpoint` | 本次輸入產生的端點編號。更換輸入後應重新查詢 |
| `show_paths`、`query` | 顯示主機與路徑須明確指定 true。搜尋方法或類型時不分大小寫，開啟顯示後可搜尋路徑 |
| `slow_ms`、`increase_ms` | 毫秒正整數，最大 86,400,000 |
| `offset`、`limit` | 從零開始，每頁 1 至 20 筆。路徑很長時會縮短分頁。直接用 `next_offset` 續查，直到 null |

JSON 工具請求與 `--har-report -` 上限 64 KiB，包含跳脫字元。桌面網頁每份貼上上限 8 MiB，移除不需要的欄位後兩份合併的工具請求仍須符合 64 KiB 限制。大型報告請使用 `--current` 與 `--baseline` 檔案模式。

## 數字的解讀

- 依 [HAR 1.2 計時欄位](https://github.com/ahmadnassri/har-spec/blob/master/versions/1.2.md#timings) 分段。TLS 是連線的一部分，單列參考，不重複計入。時間軸以每筆 `time` 為準，分段合計超過紀錄耗時時按比例縮放圖形，展開後可查原數值。等待包含網路和伺服器處理，無法單靠它推斷模型生成速度。
- 只統計 HTTP、HTTPS。其他協定計入 `ignored`。時間採含時區的 RFC 3339 `startedDateTime`，以第一筆開始為零。重疊請求的 `span_ms` 取最晚結束與最早開始的差距。缺少有效總耗時時，圖中顯示已知下限，`span_partial` 為真。
- 計時單位為毫秒，精度至微秒。缺少的分段或 -1 會顯示未知，零仍是有效值。耗時 -1 不進入 P95。P95 依有效樣本數乘以 0.95 再向上取整的排名計算，少於 20 筆時等同最大值。沒有有效樣本時為 null。
- 狀態碼 0、-1、4xx、5xx 計為失敗。回應本文位元組來自 `response.bodySize`，未包含標頭。合計僅含已知大小，以十進位字串回傳，`unknown_sizes` 是未知的筆數。
- 同一 HTTP 方法、標準化來源及路徑視為同一端點，忽略查詢字串、片段和 URL 帳密。若服務透過查詢參數切換負載或模型，請分開擷取。雙方都能算出 P95 時才計算 `delta_ms`。新增、缺少或未計時都不算變慢。
- AI 與 MCP 篩選參考 [LocalAI 路由](https://github.com/mudler/LocalAI/blob/master/core/http/routes/openai.go) 和 [Codex Responses 用戶端](https://github.com/openai/codex/blob/main/codex-rs/codex-api/src/endpoint/responses.rs)。識別 Responses、Chat Completions、Completions、Embeddings、部分模型、分詞、生成圖片與 MCP 的常見路徑。僅依路徑和方法推估類型，不代表已確認供應商，也不含模型或工具參數。
