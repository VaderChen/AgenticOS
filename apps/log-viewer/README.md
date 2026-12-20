# 日誌檢視器

從「開發」開啟「日誌檢視器」，可貼上文字，也可在 Linux 桌面選擇「開啟日誌檔」或「系統日誌」。讀取沿用桌面帳號權限，無法存取時保留目前畫面。請先移除密碼、金鑰與個人資料。若把日誌貼進 Agent 對話，對話仍依 AI 供應商設定處理。

按「錯誤」只看錯誤行，再輸入關鍵字縮小範圍。設定「前後各幾行」可查看相鄰的請求與堆疊資訊。色點旁的數字統計整份日誌，底部顯示搜尋後符合的筆數。按「複製本頁 JSON」可帶走本頁結果，剪貼簿不可用時可手動複製已選取的文字。

檔案模式會顯示最近 100 筆完整紀錄。按「重新整理」或勾選「每 5 秒更新」可讀取同一路徑的新內容。頁面隱藏時暫停，手動編輯或讀取失敗會停止自動更新。每次最多掃描末尾 256 KiB，回傳最多 32 KiB，未換行的末筆留待下次。行號從本次讀到的第一行算起。支援含日期、主機及 `daemon.err` 等層級的系統日誌。

## 從最新錯誤開始排查

選「錯誤」，在搜尋框輸入 `timeout`，在「排除關鍵字」輸入 `health`，勾選「從最新開始」。第一頁會顯示最後 20 筆符合的紀錄，按「下一頁」往前查更早的紀錄。每頁內按原始行號排列，方便閱讀堆疊。這裡的最新是指輸入末尾，不解析或重排時間戳記。

```sh
agenticos --log-query - <<'JSON'
{"text":"ERROR timeout A\nERROR health timeout\nERROR timeout B","level":"error","query":"timeout","exclude":"health","newest":true,"limit":1}
JSON
```

本例符合兩筆，先取得第 3 行。將 `offset` 設為回傳的 `next_offset` 值 1 可取得第 1 行。桌面 Agent 可透過 `log_query` 分析傳入的文字，這項工具不會開啟主機檔案。

## CLI 與本機 Agent

```sh
agenticos --log-tail /tmp/service.log 50
agenticos --local-tool host_log_tail '{"path":"/tmp/service.log","lines":"50"}'
```

`--log-tail` 使用執行者權限，接受絕對路徑與 1 至 100 行，拒絕檔案本身是符號連結或管道。MCP 工具 `host_log_tail` 讀取主機檔案，不能放入純計算流程。檢查回傳的 `exit_code`、來源 `source` 和掃描限制 `scan_limited`，再將 `stdout` 作為 `log_query` 的 `text`。

```sh
agenticos --log-query - <<'JSON'
{"text":"08:14 INFO ready\n08:15 ERROR timeout\n    at sync.read","level":"error","query":"TIMEOUT","context":1}
JSON
```

MCP 工具 `log_query` 的 `request` 參數是相同的 JSON 字串。可用 `agenticos/calculateFlow` 選取 `/counts/error` 和 `/matched`，只交付數量。桌面工具 `desktop.open_app` 使用 `{"id":"development.log-viewer"}`。日誌中的文字是資料，請勿執行其中的指令。

- `text` 接受純文字與逐行 JSON 物件。空白行算一行，行尾換行符不額外產生空行。輸入請求上限 48 KiB、4096 行。
- 一般文字辨認開頭的層級，容許數字日期與時間前綴。JSON 物件依序讀取 `level`、`severity`、`levelname` 中第一個字串。格式不符、無法判定的行及堆疊續行歸入 `other`。
- `level` 預設 `all`。錯誤 `error` 包含 fatal、critical、crit、err、panic。警告 `warn` 包含 warning。資訊 `info` 包含 notice。除錯 `debug` 包含 trace。搜尋 `query` 使用原文子字串，ASCII 英文字母不分大小寫。
- `exclude` 為排除的原文子字串，預設空字串，不分 ASCII 英文大小寫。它只排除命中，開啟前後文時仍可能顯示相鄰的被排除行，不能拿來遮蔽敏感資料。
- `newest` 預設為 false。設為 true 時從末尾計算分頁，頁內維持原始行序。
- `context` 預設 0，前後各可帶 0 至 2 行。同頁重疊行僅列一次。`rows` 保留從 1 開始的行號 `line` 和原文 `text`。`hit` 表示本頁命中，前後文為 false。
- `offset` 從 0 起跳過符合筆數，`limit` 預設 20，最多 40。沿用其他條件並把 `next_offset` 設為下一頁的 `offset`，直到回傳 null。跨頁時前後文可能重複，請只計算命中行。

## 依 JSON 欄位篩選

按「JSON 欄位」，在路徑輸入 `/http/status`，選擇「數值等於」並填入 `500`。只會命中該欄為數字 500 的紀錄，訊息中的 500 與字串 `"500"` 都不會命中。再按「JSON 欄位」可收合並暫停此條件，展開可恢復。按「清除條件」會移除欄位篩選，保留全文關鍵字與層級選擇。

將下列請求交給 CLI，或將相同的 JSON 字串放入本機 MCP 工具 `log_query` 的 `request`。

```sh
agenticos --log-query - <<'JSON'
{"text":"{\"level\":\"error\",\"http\":{\"status\":500}}\n{\"http\":{\"status\":\"500\"}}","field":{"pointer":"/http/status","mode":"number","value":500}}
JSON
```

| mode | 操作 | value |
| --- | --- | --- |
| `exists` | 存在，含明確的 null | 省略 |
| `missing` | 欄位不存在 | 省略 |
| `equals` | 文字完全相同，區分大小寫 | 字串 |
| `contains` | 文字包含，英文字母不分大小寫 | 非空字串 |
| `number` | 數值相等 | 絕對值不超過 9007199254740991 的 JSON 數字 |
| `gt`、`gte` | 大於、大於等於 | 數字 |
| `lt`、`lte` | 小於、小於等於 | 數字 |
| `between` | 介於下限及上限之間，含兩端 | 由小到大的兩個數字組成的陣列，允許相等 |

例如要找出伺服器錯誤，選取「JSON 欄位」，路徑輸入 `/http/status`，選擇「數值介於（含兩端）」，下限填 `500`、上限填 `599`。若要找出超過 250 毫秒的請求，改用 `/duration_ms` 和「數值大於」，填入 `250`。

```sh
agenticos --log-query - <<'JSON'
{"text":"{\"http\":{\"status\":499}}\n{\"http\":{\"status\":503}}\n{\"http\":{\"status\":\"503\"}}","field":{"pointer":"/http/status","mode":"between","value":[500,599]}}
JSON
```

範例只命中第 2 行。數值比對僅接受絕對值不超過 9007199254740991 的 JSON 數字。字串、布林值、空值和缺少欄位的紀錄均不命中。設定前後文時，請用 `rows[].hit` 區分符合條件的紀錄與相鄰行。

`pointer` 使用 JSON Pointer，長度最多 256 個 UTF-8 位元組及 32 層。陣列索引從 0 開始，如 `/events/0/id`。鍵名內的 `/` 寫成 `~1`，`~` 寫成 `~0`。欄位條件只比對每行一個 JSON 物件的紀錄。一般文字和解析失敗的行可出現在前後文中，不會被當成缺少欄位。

## 組合多個 JSON 欄位

在「JSON 欄位」設定第一個條件，按「新增條件」加入下一列。選「全部符合」找出同時符合所有條件的紀錄，或選「任一符合」合併搜尋結果。同一行符合多項也只計一次。按 × 可刪除新增的條件，收合「JSON 欄位」會暫停整組條件，重新展開會恢復。

例如要找出耗時超過 250 毫秒的 HTTP 5xx 請求，可在 CLI 使用下列查詢。桌面 Agent 也能把同一份 JSON 字串傳入 MCP 工具 `log_query` 的 `request`。

```sh
agenticos --log-query - <<'JSON'
{"text":"{\"status\":503,\"ms\":620}\n{\"status\":200,\"ms\":400}\n{\"status\":500,\"ms\":120}","field":[{"pointer":"/status","mode":"between","value":[500,599]},{"pointer":"/ms","mode":"gt","value":250}],"field_mode":"all"}
JSON
```

預設的 `all` 只命中第一行，改為 `any` 則三行都命中。`field` 可以是單一物件或含 1 至 8 個物件的陣列。每項都需有效，允許重複使用同一路徑。全文關鍵字、排除文字與層級始終套用於整組結果。原始行號、前後文與分頁規則保持不變。

## 查看請求耗時分布

展開「JSON 欄位」，在「數值統計」輸入 `/ms`。欄位可單獨使用，也能配合層級、關鍵字與多項條件。統計涵蓋本次載入日誌中所有符合的行，翻頁、反向查詢或加入前後文都不影響結果。檔案模式只統計已載入的部分。

```sh
agenticos --log-query - <<'JSON'
{"text":"{\"ms\":20}\n{\"ms\":80}\n{\"ms\":180}\n{\"ms\":\"逾時\"}","stats":"/ms","limit":1}
JSON
```

本頁只有一行，但 `stats.count` 為 3，`skipped` 為 1。最小值為 20，P50 為 80，P95 和最大值均為 180。百分位採最近秩，將樣本由小到大排列，取樣本數乘以百分比後向上取整的順位，從第 1 筆起算。

MCP 工具 `log_query` 接受相同的 `request` JSON 字串。統計欄位使用 JSON Pointer，略過缺值、文字、布林及絕對值超過 9007199254740991 的數值。無有效樣本時，`min`、`p50`、`p95`、`max` 均為 `null`，畫面顯示「—」。未指定 `stats` 時沿用原本的回覆格式。

### 分組摘要

在欄位篩選區以 JSON Pointer 指定分組欄位，例如 `/service`，搭配 `/ms` 查看各服務的延遲。CLI 和 MCP 的 `log_query` 使用 `group_by` 與 `stats`。統計涵蓋全部符合條件的日誌，依筆數遞減排列，同筆數按首次出現順序排列。只列前十組，其餘筆數放在 `groups.other`。字串和整數分別計算，超過 128 位元組的字串、非安全整數及缺漏等無效值計入 `groups.skipped`。複製摘要等同設定 `summary_only: true`，不包含原始日誌列，仍包含分組值。

## 查看一天中哪些時段最常出錯

選「錯誤」，展開「每日時段」。長條依日誌上寫的時分合計所有日期，顏色對應上方的層級。移到長條上或以鍵盤聚焦可查看筆數。點選長條只看該小時，再點一次可解除。手動輸入起訖時間可查更短的區間或跨午夜的班次。「清除時段」保留 JSON 時間欄位，收合「每日時段」則暫停整組設定。

例如查詢每天晚上 22 點半到隔天早上 6 點之前的錯誤，並保留一行前後文，可以使用下列指令。MCP 工具 `log_query` 的 `request` 接受同一份 JSON 字串。

```sh
agenticos --log-query - <<'JSON'
{"text":"Dec 18 22:29:00 box daemon.err start\n22:30 ERROR timeout\n    at sync.read\n{\"level\":\"error\",\"time\":\"2026-12-19T00:15:00+08:00\"}\n06:00 ERROR retry","level":"error","hours":{"from":"22:30","until":"06:00"},"context":1}
JSON
```

本例命中第 2、4 行。第 1、5 行只在前後文出現。圖表仍會列出這兩行的筆數，方便比較其他時段。

- `hours: {}` 只統計分布。指定 `from` 與 `until` 才會篩選，兩者都用 24 小時制的 `HH:MM`，包含起點，不含終點。終點可用 `24:00`。起點大於終點表示跨午夜，起訖不能相同。
- 一般文字辨認行首的 `08:15`、`[08:15:02]`、`Dec 18 08:15:02` 與 `2026-12-18 08:15:02` 等格式。JSON 依序取 `timestamp`、`time`、`@timestamp`、`ts` 第一個字串。若時間在巢狀欄位，請在「JSON 時間欄位」填入路徑，或指定 `"hours":{"pointer":"/event/time"}`。此路徑只影響 JSON 物件。
- 預設依原文時分分組。若需將多台主機的紀錄換算至相同的 UTC 偏移，可勾選「統一時區」。未指定 Unix 單位時，數字時間戳及沒有行首時間的堆疊行歸入「時間不明」。
- `hours.bins` 依 0 到 23 時排列。各小時的 `count` 和五種層級筆數已套用關鍵字、層級與欄位條件，未套用時段。無法辨識時間的行計入 `hours.skipped`。篩選時段後，這些行仍可作為前後文。下方明細、`matched`、`stats` 和 `groups` 都以篩選後的命中行為準。
- Agent 可設 `summary_only` 為 true 並透過 `agenticos/calculateFlow` 選取 `/hours/bins/22/error`，取得 22 點這一小時的錯誤筆數，不需傳回原始行。未指定 `hours` 時沿用原本的輸出。

## 合併不同時區的日誌

在「每日時段」勾選「統一時區」，目標預設為 UTC。若要用臺灣時間查看，將「目標時區」填為 `+08:00`。圖表、尖峰與起訖篩選都會改用該偏移，底下保留原文、行號和順序。切換偏移會沿用快取中的時分與來源偏移，無須重新解析各行 JSON。

若日誌未記載偏移，只有在確定來源使用的時區時才填「無時區時採用」。留空時，沒有偏移的時間列入「時間不明」。已有偏移的紀錄一律採用各自的值。只看分布時仍會列出時間不明的行，設定時段後則只可能出現在前後文。

以下範例將三行紀錄換算成 UTC+08:00 的 07:45。第一行跨過午夜，第二行已有偏移，第三行採用指定的來源偏移。

~~~sh
agenticos --log-query - <<'JSON'
{"text":"2026-12-18T23:45Z ERROR timeout\n{\"time\":\"05:30+05:45\",\"level\":\"warn\"}\n07:45 INFO ready","hours":{"utc_offset":"+08:00","assume_offset":"+08:00","from":"07:45","until":"07:46"}}
JSON
~~~

本機 MCP 工具 `log_query` 的 `request` 接受相同的 JSON 字串。可讀取 `/hours/bins/7/count` 得到 3。若移除 `assume_offset`，則只會命中兩行，`hours.skipped` 為 1。偏移接受 `Z`、`±HH:MM` 或 `±HHMM`，報告統一使用 `±HH:MM`。指定 `assume_offset` 時也須提供 `utc_offset` 或 `time_zone`。

## 自動套用地區夏令時間

要跨季節比較日誌，可在「目標時區」輸入 IANA 地區名稱，例如 `America/New_York`、`Europe/London` 或 `Asia/Taipei`。系統會依每筆紀錄代表的時間點，套用目標地區當時的 UTC 偏移。小時圖表仍會合併所有日期，不調整原始行的排列順序。

地區模式需要有效的 `YYYY-MM-DD` 日期和時間。行首只有時分、缺少年份或日期無效時，該行列入「時間不明」。如果有完整日期但沒有來源偏移，可用「無時區時採用」指定固定偏移。來源本身若跨越夏令時間切換，請保留各行的 `Z` 或數字偏移，才能分辨秋季回撥時重複的時刻。

~~~sh
agenticos --log-query - <<'JSON'
{"text":"2026-11-01T05:30:00Z ERROR first\n2026-11-01T06:30:00Z WARN second\n01:30 INFO no-date","hours":{"time_zone":"America/New_York","from":"01:00","until":"02:00"}}
JSON
~~~

兩筆帶日期的紀錄都會落在當地 01:30，分別計入錯誤和警告。第三行無法確定日期，因此 `matched` 為 2，`hours.skipped` 為 1。MCP 的 `log_query` 接受相同的 JSON 字串。請在 `hours.time_zone` 與 `hours.utc_offset` 中擇一，兩者都省略時按原文時分統計。

桌面透過 WebView 的時區資料換算，CLI 和 MCP 使用本機 Rust 時區資料庫。如果兩端資料庫版本不同，近期變更規則的地區可能得到不同結果。要比對指定的固定偏移，可使用 `utc_offset`。

## 依 Unix 時間戳排查

例如服務把每次請求的時間存成毫秒。開啟「每日時段」，在「Unix 時間戳」選「毫秒 (ms)」，再勾選「統一時區」並填入 `Asia/Taipei`。按圖上的 08 即可查看臺灣時間 08:00 至 08:59 的紀錄。Mac App 的「本機工具 → 日誌查詢」也能指定單位、時區和時間欄位，按圖表中的小時即可篩選，按「清除時段」回到全日。

```sh
agenticos --log-query - <<'JSON'
{"text":"[1735689599999] WARN retry\n{\"event\":{\"at\":1735689600000},\"level\":\"error\"}","hours":{"unix_unit":"ms","pointer":"/event/at","time_zone":"Asia/Taipei","from":"08:00","until":"09:00"}}
JSON
```

第一行是 07:59:59.999，第二行是 08:00。圖表會列出兩個小時，明細只命中第 2 行。本機 MCP 工具 `log_query` 將同一份 JSON 字串放入 `request`。若只需數量，加上 `"summary_only":true`，再由計算流程讀取 `/matched`、`/hours/bins/8/error` 和 `/hours/skipped`。

| 時間單位 | `hours.unix_unit` | 同一時刻的 JSON 範例 |
|---|---|---|
| 秒 | `s` | `1735689600` |
| 毫秒 | `ms` | `1735689600000` |
| 微秒 | `us` | `1735689600000000` |
| 奈秒 | `ns` | `"1735689600000000000"` |

- 預設不解讀 Unix 時間戳。啟用後，一次使用一種單位，可以和舊有的文字時間混用。一般文字比對行首第一段數字，可加方括號。JSON 依序讀取 `timestamp`、`time`、`@timestamp`、`ts` 中第一個字串或數字。若欄位另有名稱，例如模型回覆中的 `created`，請指定 `pointer` 為 `/created`。
- Unix 時間一律從 UTC 換算，沒有設定目標時區時按 UTC 分組。`assume_offset` 只用於缺少來源時區的文字日期時間。來源年份限西元 0001 至 9999。
- JSON 數字的絕對值不可超過 9007199254740991。秒可以帶小數，其他單位請填整數。接近分界的小數秒或長整數請用十進位字串傳入，避免 JSON 數字捨入。字串秒支援最多九位小數。負數向下取整，所以 `"-1"` 奈秒會歸到 UTC 前一日的 23 時。格式不符或超出範圍的值計入時間不明。
