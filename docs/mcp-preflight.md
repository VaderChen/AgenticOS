# 在執行多步任務前核對工具參數

一次檢查 1 至 16 筆調用。預檢會依目前的允許清單、排除清單和工具規格逐筆檢查，不會執行工具。需要桌面工具時，同一批共用一次桌面目錄查詢。預檢不預留資源，也不保證執行時桌面仍解鎖、檔案存在或參數符合業務條件。

## 終端機

```sh
agenticos --local-tool --check-batch --allow uuid_generate <<'JSON'
{"calls":[
  {"name":"uuid_generate","arguments":{"version":"v7","count":"2","format":"standard"}},
  {"name":"uuid_generate","arguments":{"version":"v4","count":2}}
]}
JSON
```

第一筆通過。第二筆的 count 需要改成字串，還要補上 format。預設命令成功讀取並產生報告時結束碼為 0。自動化流程應檢查回覆的 schema_valid，只有整批皆符合規格才會是 true。批次格式錯誤或超出上限則以非零結束碼退出。

## MCP 用戶端

初始化後先檢查回覆的 `capabilities.experimental["agenticos/checkTools"].maxCalls`。支援此 AgenticOS 擴充的用戶端可傳送以下 JSON-RPC 請求。

```json
{"jsonrpc":"2.0","id":12,"method":"agenticos/checkTools","params":{"calls":[{"name":"uuid_generate","arguments":{"version":"v7","count":"2","format":"standard"}}]}}
```

一般與按需模式都填實際工具名稱。每筆必填 name、arguments，無參數時填空物件。支援結果轉換的工具可加上 steps。批次預檢不接受 execute 或 check_only 旗標。

結果的 valid_count 是通過筆數。results 保留原順序與重複項目，index 從 0 起算。invalid_call 表示單筆格式不符，invalid_tool_arguments 的 argument_issues 提供欄位診斷。未授權、未知或暫時無法使用的工具統一回傳 unavailable。預檢不會回傳使用者提供的參數值。正式調用仍須逐筆通過當時的權限及參數檢查。

## 取得修正參數所需的規格

遇到缺欄、型別或選項錯誤時，可以在同一次預檢取得輸入規格。MCP 用戶端先確認 `capabilities.experimental["agenticos/checkTools"].includeErrorSchemas` 為 true，再將下列物件作為 `agenticos/checkTools` 的 params。CLI 可將相同物件傳給 `agenticos --local-tool --check-batch` 的標準輸入。

```json
{"include_error_schemas":true,"calls":[
  {"name":"cli.uuid_generate","arguments":{"version":"v7","count":2}}
]}
```

按 `results[0].tool` 找到 `error_schemas.uuid_generate`，即可查到 count 必須為字串，以及 format 的可用選項。將 count 改成 `"2"` 並補上 `"format":"standard"` 後再預檢。即使同一工具有多筆錯誤，也只回傳一份規格。

預設省略 `error_schemas`。開啟後若沒有參數錯誤，該欄為空物件。未授權、未知、格式錯誤的調用和單純的轉換步驟錯誤都不會附帶輸入規格。

## 一併檢查結果轉換

可用 `is:transformable` 搜尋可轉換的工具。MCP 用戶端可讀取同一項初始化能力的 `maxSteps` 和 `maxStepBytes`。每筆可指定 1 至 8 步，整份步驟陣列轉為緊湊 JSON 後最多 4,096 個 UTF-8 位元組。未列出這兩個欄位的舊版服務可改用按需模式的單筆 `agenticos.call` 並指定 `check_only: true`。

```sh
agenticos --local-tool --check-batch --allow json_tools <<'JSON'
{"calls":[
  {"name":"json_tools","arguments":{"mode":"compact","text":"[]"},"steps":[{"op":"select","pointer":"/text"},{"op":"sha256"}]},
  {"name":"json_tools","arguments":{"mode":"compact","text":"[]"},"steps":[{"op":"select"},{"op":"sha256"}]},
  {"name":"json_tools","arguments":{"mode":"compact"},"steps":[{"op":"select"}]}
]}
JSON
```

第一筆會回傳 `steps_checked` 為 2。第二筆缺少 pointer，回傳 `invalid_steps`，其中 `step_issues.indexes` 為 `[0]`。索引從 0 開始。若步驟不是陣列、數量超限或資料過大，`step_issues.reason` 分別為 `expected_array`、`step_count` 或 `too_large`。工具不支援轉換時回傳 `unsupported_steps`。

第三筆同時缺少工具參數 `text` 和第一步的 `pointer`。主錯誤仍為 `invalid_tool_arguments`，用戶端可同時讀取 `argument_issues.missing` 和 `step_issues.details`，一次補齊兩個欄位。若工具不支援轉換，`step_issues.reason` 會是 `unsupported_steps`。若只有參數錯誤，`steps_checked` 表示通過格式檢查的步驟數量，整筆的 `schema_valid` 仍為 false。

新版在保留 `indexes` 的同時，會依序將每個錯誤步驟的第一個問題放在 `step_issues.details`。例如第一步缺少路徑、第三步的排名筆數為零，回覆中會包含以下內容。

```json
{
  "reason": "invalid_steps",
  "indexes": [0, 2],
  "details": [
    {"index": 0, "reason": "missing_field", "field": "pointer"},
    {"index": 2, "reason": "invalid_setting", "field": "limit"}
  ]
}
```

`missing_field` 表示缺少欄位，`invalid_structure` 表示操作名稱、欄位或型別不符合規格，`invalid_setting` 表示設定不適用。只有能確定欄位時才會附加 `field`。用戶端可用外層結果的 `index` 定位調用，再用 `details` 內的 `index` 定位步驟，修正後重新預檢。舊版服務沒有 `details` 時仍可使用 `indexes`。

預檢先核對授權與參數，再檢查步驟結構。預設不會執行轉換，也無法預知回傳資料是否含指定欄位。要執行已檢查的轉換，請在按需模式將同一筆調用交給 `agenticos.call`。

## 單獨預檢轉換設定

```sh
agenticos --transform --check '[{"op":"rank","pointer":"/size","limit":5},{"op":"pluck","pointer":"/name"}]'
```

成功時回傳 `{"schema_valid":true,"steps_checked":2,"executed":false}`，失敗時以非零結束碼退出。這個模式不讀檔案或標準輸入。正式執行 `--transform` 也會先解析設定，再讀取輸入。

批次預檢、按需工具調用和獨立轉換共用步驟檢查。可在派送前發現 JSON 路徑格式、排名筆數、行號與前後文、數值篩選條件、重複欄名、分組保留欄名及格式選項錯誤。例子中的 `limit` 若填 0，批次預檢會回報 `step_issues.indexes` 為 `[0]`。即使預檢通過，實際資料缺少 size、值無法排序或結果超過大小限制時仍會失敗。

## 正規表示式步驟

在取得來源工具的結果前，系統會先編譯各個 `regex_*` 步驟的模式，核對旗標、群組名稱與編號、範本長度、指定取代筆次的格式，以及保留行的前後文設定。正式執行時，同一次調用會沿用已編譯的模式。獨立預檢不會保存模式供後續請求使用。

```sh
agenticos --transform --check '[{"op":"select","pointer":"/text"},{"op":"regex_values","pattern":"(?P<code>[0-9]+)","group":"code"}]'
```

將第二步的 `group` 改為 `missing`，CLI 會回報第 2 步設定錯誤，MCP 批次預檢會回報 `step_issues.indexes` 為 `[1]`。正規表示式編譯錯誤不回傳原始模式。若要比對左括號等字面符號，可加上 `"flags":"l"`。實際比對筆數、輸入和輸出大小仍須等資料到達後才能確認。

## 依群組比較數值

用 `group_count` 的 `stats_pointer` 指定每列要統計的數值。下例依捲動距離彙總 Chrome 首次內容繪製時間，再找出平均時間最長的一組。輸入檔每行須為一筆 JSON，另行輸出的解碼測試紀錄請分開保存。

```sh
steps='[{"op":"group_count","from":"jsonl","fields":[{"name":"scroll_px","pointer":"/scroll_px"}],"stats_pointer":"/fcp_ms"},{"op":"rank","pointer":"/stats/mean","limit":1}]'
agenticos --transform --check "$steps"
agenticos --transform "$steps" < sites.jsonl
```

以 MCP 呼叫 `data_pipeline` 時，把步驟陣列序列化為 `steps` 字串。使用 `agenticos.call` 處理工具結果時直接傳步驟陣列，依來源選擇 `from` 和 `rows_pointer`。

外層 `count` 計算全部列，`stats.count` 只計算 JSON 數字。字串、布林值、物件、陣列與 null 計入 `stats.non_numeric`。沒有數值時 `min`、`max`、`mean` 都是 null。缺欄、路徑上有重複鍵或整數無法精確轉成雙精度數值時，整步失敗。預檢會先攔下錯誤的路徑語法及與輸出欄位 `stats` 同名的分組鍵。可同時使用 `distinct_pointer`，需要明細時再開啟 `include_rows`。

## 選用的數值預檢

可在工具目錄清空搜尋欄後按勾號，或以 `agenticos --find-tools "is:checkable" --json` 查詢支援數值預檢的工具。MCP 的 `agenticos.search` 也接受這個條件，可搭配 `name:`、`app:` 或 `param:`，結果仍受連線權限限制。搜尋不會執行試算。

當 MCP 回報 `capabilities.experimental["agenticos/checkTools"].checkValues` 為 true，可在批次最外層傳入 `check_values: true`。CLI 使用相同格式。

```sh
agenticos --local-tool --check-batch --allow percentage_calc <<'JSON'
{"check_values":true,"calls":[
  {"name":"percentage_calc","arguments":{"request":"{\"mode\":\"share\",\"a\":\"1\",\"b\":\"0\"}"}},
  {"name":"percentage_calc","arguments":{"request":"{\"mode\":\"reverse\",\"a\":\"960\",\"b\":\"-20\"}"},"steps":[{"op":"select","pointer":"/value"}]}
]}
JSON
```

兩筆都符合參數規格。第一筆因分母為零得到 `invalid_input`，第二筆得到 `valid`。若改為取不存在的欄位，第二筆會得到 `invalid_step_input` 與從 0 起算的失敗步驟 `index`。

只有已授權且符合規格的項目才有 `results[].value_check.status`。用戶端應逐筆讀取此欄位，`schema_valid` 和 `valid_count` 仍只表示規格檢查結果。未支援的工具回覆 `unsupported`，無法據此判斷數值是否有效。

預檢只在記憶體內執行已列入純計算清單的函式與指定的轉換步驟，不派送工具，不回傳試算結果或原始錯誤內容。涵蓋計算機、整數運算、單位換算、傳輸時間估算、編解碼、資料校驗碼、生活試算六項、工時、加權平均、清單比較、版本比較、排程預覽、網址解析、磁碟陣列容量、JSON 工具、路徑取值與分頁、鍵名查詢、排名與分組排名、陣列合併與集合運算、JSON Patch 與記錄比較、工作日、圖片縮放與列印、網段、權限換算與比較、umask 試算和色彩對比。使用 `agenticos --find-tools is:checkable --limit 32` 查詢目前支援的工具。CLI 使用 `--json` 時，若 `more` 為真，將回應中的 `next_offset` 傳給下一次查詢的 `--offset`。省略或關閉此選項時不做試算。

預檢通過表示函式接受輸入。以 `data_checksums` 為例，格式正確但不相符的預期校驗碼仍可用於比對。要確認實際比對結果，請正式呼叫工具。檔案校驗工具不會在預檢時讀取檔案。

以下範例會找出無法計算的第二個算式，回應只列出狀態與索引。

```sh
agenticos --local-tool --check-batch --allow calculate <<'JSON'
{"check_values":true,"calls":[
  {"name":"calculate","arguments":{"expression":"(2+3)*4"}},
  {"name":"calculate","arguments":{"expression":"1/0"}}
]}
JSON
```

以百分位數查詢為例，第一步取出工具回傳的 JSON 文字，第二步檢查其中是否有 P95 欄位。將最後一個路徑改為 `/p80` 會得到 `invalid_step_input`，索引為 1。

```sh
agenticos --local-tool --check-batch --strict --allow json_tools <<'JSON'
{"check_values":true,"calls":[
  {"name":"json_tools","arguments":{"mode":"percentiles","text":"[30,10,20]"},
   "steps":[{"op":"select","pointer":"/text"},{"op":"select","pointer":"/p95"}]}
]}
JSON
```

## 讓自動化流程在預檢失敗時停止

在 `--check-batch` 後緊接 `--strict`，只要有任一筆規格不符或工具不可用，程式便在輸出完整 JSON 報告後以非零結束碼退出。啟用 `check_values` 時，每一筆還必須通過試算，未支援試算也會使嚴格模式失敗。

```sh
agenticos --local-tool --check-batch --strict --allow percentage_calc <<'JSON'
{"check_values":true,"calls":[
  {"name":"percentage_calc","arguments":{"request":"{\"mode\":\"share\",\"a\":\"1\",\"b\":\"0\"}"}}
]}
JSON
```

上例的分母為零，因此規格檢查通過，但試算失敗。CLI 和 MCP 的 `agenticos/checkTools` 在啟用試算時都會提供 `value_summary`。MCP 用戶端可從初始化能力的 `valueSummary` 判斷是否支援。

| 欄位 | 意義 |
| --- | --- |
| `all_valid` | 全部呼叫均通過規格與試算 |
| `valid_count` | 通過試算的筆數。外層同名欄位只計算規格通過的筆數 |
| `invalid_indexes` | 輸入值或轉換步驟試算失敗 |
| `unsupported_indexes` | 規格正確但工具不支援試算 |
| `skipped_indexes` | 工具不可用或規格不符，跳過試算 |

三組索引均從 0 開始，對應原始 calls 的位置。可按索引查閱 results 取得個別原因。

## 同時檢查投影片和列印版面

`image-layout` 範本接受原圖像素、投影片像素、對齊位置、可印範圍（毫米）及目標 PPI。它只需要尺寸，不會讀取圖片或送出列印工作。

```sh
layout='{"source":"4032x3024","target":"1920x1080","anchor":"center","paper":"297x210","ppi":"300"}'
agenticos --local-tool --check-prompt image-layout "$layout"
agenticos --local-tool --run-prompt image-layout "$layout"
```

上例在投影片完整放入時左右各留 240 像素，選擇填滿時原圖上下各裁掉 378 像素。列印以原圖另外計算，完整放入為 365 PPI，填滿為 344 PPI，兩者都符合 300 PPI 的要求。

MCP 可用 `prompts/get` 取得範本，將上例的 JSON 物件放入 `arguments`，並指定 `name` 為 `image-layout`。連線必須同時允許 `image_size_calc` 和 `image_print_size`。範本會先驗證兩組輸入，任一組無效就停止。按需模式會為每一步產生 `agenticos.call` 呼叫。

## 預檢純計算結果

CLI 和 MCP 的 `agenticos/checkTools` 都接受以下計畫。排程從週五開始，兩項工作依序共需五個工作天。預檢會核對完工日、任務數及第二項工作是否在關鍵路徑上。

```sh
agenticos --local-tool --check-batch --strict <<'JSON'
{"check_values":true,"calls":[{"name":"project_schedule","arguments":{"request":"{\"start\":\"2026-12-18\",\"rows\":\"A\\t企劃\\t2\\nB\\t設計\\t3\\tA\"}"},"expect":[{"pointer":"/finish","equals":"2026-12-24"},{"pointer":"/tasks","length":2},{"pointer":"/tasks/1/critical","equals":true}]}]}
JSON
```

在計畫啟用 `check_values: true` 後，每項呼叫可選填 `expect`，限 1 至 16 個條件，壓縮空白後的 JSON 合計最多 4096 位元組。每個條件以 JSON Pointer 指向結果欄位，空字串代表整份結果。另選一種運算。

- `schema` 核對 [JSON Schema 子集](../apps/output-check/README.md)，可搭配 `each`。無效規格、結果不符與超過檢查工作量分別回報 `invalid_schema`、`schema_mismatch`、`schema_limit`。初始化時可在 `capabilities.experimental["agenticos/checkTools"].expect.schema` 查詢支援的規則。
- `equals` 比對 JSON 值，不將字串轉成數字。
- `contains` 在字串中找區分大小寫的子字串，或在陣列中比對完整的 JSON 元素。字串的搜尋值必須是字串。找不到時回報 `not_contained`。
- `exists` 指定欄位是否應存在。值為 `null` 仍算存在。
- `type` 接受 `object`、`array`、`string`、`number`、`boolean` 或 `null`。
- `length` 計算陣列元素、物件鍵或字串的 Unicode 純量值數目。
- `lt`、`lte`、`gt`、`gte` 分別比對小於、小於等於、大於、大於等於。上下限都要檢查時，對同一個指標寫兩個條件。界限必須是 JSON 數字，否則預檢回報 `invalid_bound`。實際值為字串、布林值或空值時回報 `not_number`，不會轉型。未通過時分別回報 `upper_bound_failed` 或 `lower_bound_failed`。

若有 `steps`，條件比對轉換後的結果，使用 `/text` 取得文字，`/bytes` 取得 UTF-8 位元組數。預檢只在本機試算既有清單中的純計算工具，不派送呼叫。條件未通過時，`value_check.status` 為 `expectation_failed`，`failures` 列出從零起算的條件索引與原因，省略路徑、預期值與實際值。請檢查 `value_summary.all_valid` 或使用 `--strict` 的結束碼，單看 `schema_valid` 無法判斷結果是否符合預期。

### 用現有條件重播模型或工具輸出

可將 `expect` 放在 `output_eval` 的 `suite.expect` 供整批案例共用，或放在個別案例的 `expect`。附上 `baseline` 即可核對前後兩版。在流程中使用 `{"pointer":"/comparison/regressions","equals":0}` 可檢查是否沒有退步。若要求本次每一筆都通過，則使用 `{"pointer":"/valid","equals":true}`。兩者在基準已有失敗案例時的意義不同。詳見 [Agent 回歸測試](../apps/output-eval/README.md)。

### 逐列驗證

把 `pointer` 指向陣列，並加上相對每筆資料的 JSON Pointer `each`。空字串代表該筆本身。這裡的 `each` 只用於檢查，不改寫陣列。以下請求會核對每組檔案數都大於 0，並檢查第一組副檔名。

```json
{"jsonrpc":"2.0","id":14,"method":"agenticos/checkTools","params":{"check_values":true,"calls":[{"name":"storage_report","arguments":{"request":"{\"data\":\"120,src/main.rs\\n80,src/lib.rs\"}"},"expect":[{"pointer":"/items","each":"/count","gt":0},{"pointer":"/items/0/name","contains":"rs"}]}]}}
```

各條件只回報首筆不符的 `item_index`，從 0 起算。空陣列回報 `empty_array`，非陣列為 `not_array`，超過 4,096 筆為 `too_many_items`。群組分頁時，檢查範圍限本次回傳的頁面。MCP 可由 `capabilities.experimental["agenticos/checkTools"].expect` 查詢 `each` 限制和支援的運算。視窗操作見 [Agent 工具測試台](../apps/tool-check/README.md)。

### 在按需模式只查詢判定結果

以 `agenticos --mcp --defer-tools --allow frame_report` 啟動，完成初始化後，送出以下 `tools/call` 的 `params`。這個例子檢查 P95 是否小於或等於 18 毫秒，以及是否沒有取樣超過三個更新週期。

```json
{"name":"agenticos.call","arguments":{"name":"frame_report","check_only":true,"arguments":{"request":"{\"source\":\"webview_interval\",\"refresh_millihertz\":60000,\"samples_us\":[16000,16500,16666,17200]}"},"expect":[{"pointer":"/p95_us","lte":18000},{"pointer":"/period_counts/3","equals":0}]}}
```

`check_only: true` 單獨使用時只檢查規格。加上 `expect` 才會在本機試算，使用和批次預檢相同的純計算清單與轉換規則。結果只含診斷，沒有原始樣本。請以 `structuredContent.value_check.status` 是否為 `valid` 判斷通過。條件不符為 `expectation_failed`，工具不支援試算則為 `unsupported`。這兩種狀況都不會自動改為執行。未傳 `check_only: true` 卻提供 `expect`，或將兩者放到外層，請求都會遭拒。

多步純計算的每一步也能使用這些數值條件。任一步未通過即停止，`failed_index` 從零起算，`diagnostic.value_check.failures` 可查出失敗的條件索引和原因，不傳回部分結果。

## 專案和桌面診斷範本

`project-review` 接受上例的 `arguments`，可用 `--run-prompt` 取得實際工期與各項任務可延後天數。Linux 桌面另提供下列繪圖診斷範本，也可透過 MCP 的 `prompts/get` 展開。

```sh
agenticos --local-tool --run-prompt webview-render '{}'
agenticos --local-tool --run-prompt chrome-render '{}'
agenticos --local-tool --run-prompt gpu-clients '{}'
```

`webview-render` 取樣 WebView 的影像傳輸，`chrome-render` 需要已顯示網頁的 Chrome 工作階段。兩者都會另外查詢桌面合成紀錄。兩段取樣時間可能不同，更新次數無法直接換算成螢幕幀率。

`gpu-clients` 依序查詢 GPU 用戶端、WebView 效能和瀏覽器狀態。程序開啟繪圖裝置只能證明它持有裝置連線，實際負載需另查 `gpu-load`。

以 `agenticos --gpu-clients --json`、`agenticos --local-tool desktop_gpu_clients '{}'` 或同名本機 MCP 工具查詢。每個角色的 `buffer_memory` 按繪圖節點列出 DRM 常駐緩衝區大小 `resident_bytes`，以及其中的 `vram_bytes` 和 `gtt_bytes`。三者的回報數分別是 `reporting_clients`、`vram_clients` 和 `gtt_clients`。舊版桌面可能沒有這個陣列。沒有讀值為 `null`，有回報且為零時才顯示 0。請分別核對此處和 `engine_times` 的 `partial`。

同角色同節點依 DRM 客戶端去重，區域資料優先取 `drm-resident-*`，未提供時才取 `drm-memory-*`。不同客戶端仍可能共用緩衝區，不可將數值加上程序 RSS、當成全卡實際用量，或用來判斷模型可用顯存。推論裝置的剩餘顯存請查 `local_ai_pool_status`。欄位定義見 [Linux DRM 用量統計](https://docs.kernel.org/gpu/drm-usage-stats.html)。

### 搜尋可用的工作範本

用 `--find-prompts` 或 MCP 擴充方法 `agenticos/findPrompts` 搜尋範本名稱、標題、描述、工具名稱或應用程式。搜尋只查看目前連線可用的範本，不會派送工具。若任一步驟未獲授權，整個範本都不會出現在結果中。仍可用標準的 `prompts/list` 列出完整清單。

```sh
agenticos --local-tool --find-prompts 日誌 --allow log_query
agenticos --local-tool --find-prompts cli.log_query
agenticos --local-tool --find-prompts app:development.log-viewer
```

初始化後先檢查 `capabilities.experimental` 是否公告此方法。`query` 限 1 至 1024 個 UTF-8 位元組，預設最多回傳 5 筆。MCP 可用 `limit` 指定 1 至 20 筆。`total` 是符合的範本總數，`prompts` 中每一筆包含名稱、標題、說明、必要參數與依序執行的工具名稱。同一工具可出現多次，代表不同步驟。

```json
{"jsonrpc":"2.0","id":1,"method":"agenticos/findPrompts","params":{"query":"日誌","limit":3}}
```

`log-review` 對同一份文字或 JSON Lines 日誌分別執行錯誤與警告查詢。每類取最後 10 筆，各保留前後一行，頁內依輸入順序排列。用 `hit` 區分符合的行和前後文。兩份結果的 `counts` 都代表整份日誌，不可重複加總。範本只處理傳入文字，請先移除密碼與個人資訊。

```sh
agenticos --local-tool --run-prompt log-review - --allow log_query <<'JSON'
{"text":"INFO start\nWARN retry\nERROR timeout\nINFO recovered"}
JSON
```

### 從 MCP 預檢與執行唯讀範本

初始化後先檢查 `capabilities.experimental` 中是否有對應方法。`prompts/get` 只展開指令。`agenticos/checkPrompt` 驗證所有步驟並回傳工具順序及 `dispatched: false`，不回傳輸入或試算結果。`agenticos/runPrompt` 會重新驗證整組權限和參數，再依序執行。兩者都使用目前連線的允許與排除規則，參數格式與 `prompts/get` 相同。

```json
{"jsonrpc":"2.0","id":2,"method":"agenticos/checkPrompt","params":{"name":"gpu-clients"}}
{"jsonrpc":"2.0","id":3,"method":"agenticos/runPrompt","params":{"name":"gpu-clients","_meta":{"progressToken":"gpu"}}}
```

成功時 `result.workflow` 是範本名稱，`result.results` 依序包含各步驟的 `name` 與 `result`，同一工具可出現多次。提供進度代碼時會在預檢後及每步完成時通知。任一步失敗就停止，不回傳部分結果。結果超過 256 KiB 時可改用 `prompts/get` 展開後逐步查詢。

## 串接本機純計算

### 只檢查流程

要在執行前檢查權限、工具參數、輸入與相依關係，可將完整流程交給 `--plan-flow`。以下範例的第二步讀取第一步的結果。

```sh
printf '%s' '{"calls":[{"name":"calculate","arguments":{"expression":"36 * 8"}},{"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/result"}}}]}' | agenticos --local-tool --plan-flow
```

成功時 `planned` 為 2，`completed` 為 0，`max_calls` 是含續頁的呼叫上限。第二步的 `depends_on` 為 `[0]`，索引從 0 起算。`deferred` 為 1，代表有一個參數要等前一步產生結果才能核對。預檢不會執行工具、讀取對話結果或傳回計時資料。正式執行時仍可能遇到計算錯誤、缺少輸出欄位或超過頁數限制。

若已將範本和資料分開，可用 `agenticos --local-tool --plan-flow --template flow.json < inputs.json`。MCP 用戶端可先確認初始化回覆含有 `capabilities.experimental["agenticos/planFlow"]`，再把完整流程物件放進 `agenticos/planFlow` 的 `params`。這兩個專用入口即使收到 `"plan_only":false` 也只做預檢。

使用 `--calculate-flow` 或 `agenticos/calculateFlow` 時，在流程物件內加入 `"plan_only":true` 即可預檢。使用標準 MCP `tools/call` 時，請先把旗標加入流程物件，再將物件編碼為 JSON 字串放進 `desktop.calculate_flow` 的 `arguments.request`。同一物件可加上 `"failure_context":true` 以取得失敗階段。

### 重用範本與檢查耗時

[Agent 流程工作台](../apps/flow-studio/README.md) 可以分開編輯範本與資料。「複製請求」產生含 `inputs` 的整份流程。「複製範本」省略 `inputs`，存成 `flow.json` 後即可用 `agenticos --local-tool --calculate-flow --template flow.json` 從標準輸入接收新的資料物件。範本檔和輸入各限 64 KiB。MCP 只接收完整內容，沒有範本路徑參數。

參數可用 `{"from":"inputs","pointer":"/算式"}` 讀取根物件的「算式」欄位。也可以在 `bindings` 中引用，保留數值、陣列與物件的型別。輸入物件不會取代任何步驟。選用 `input_schema` 時，先檢查所有步驟的工具權限，再驗證輸入。資料不符會在第一步前回報 `input_schema_mismatch`，超過規格檢查的工作量則回報 `input_schema_limit`。兩種情況的 `failed_index` 均為 0。請用字串保存超過數值精度的識別碼。

送出 `"profile":true` 時，成功報告增加依步驟排列的 `profile` 陣列。每筆的 `elapsed_us` 涵蓋該步的引用、計算、續頁及輸出擷取，`calls` 為實際呼叫次數。可配合 `result_bytes` 分析資料量。失敗時不回傳計時、大小及部分結果。預設關閉計時。支援狀態見 `capabilities.experimental["agenticos/calculateFlow"]` 的 `inputs` 與 `profiling`。

### 限制整個流程的執行時間

在最外層設定 `timeout_ms`，可接受 1 至 600000 的整數，單位為毫秒。省略時沿用原本的工具與工作階段限制。下例為整批保留 5 秒，開啟停止位置診斷。

```sh
agenticos --local-tool --calculate-flow --allow calculate <<'JSON'
{
  "timeout_ms": 5000,
  "failure_context": true,
  "batch": {"pointer": "/rows"},
  "inputs": {"rows": [{"expr": "6 * 7"}, {"expr": "9 + 3"}]},
  "calls": [{"name": "calculate", "arguments": {"expression": {"from": "inputs", "pointer": "/expr"}}}]
}
JSON
```

兩筆結果依序為 42 和 12。預檢與執行報告會帶回設定值 `timeout_ms`。單獨預檢只檢查設定，實際執行時才開始計時。計時使用單調時鐘，涵蓋執行時的整批預檢、各筆計算、續頁與輸出檢查。限時從引擎處理流程開始計算，排隊、傳輸和啟動工具服務的時間另計。

引擎在步驟間、每頁呼叫前後及交付結果前檢查時限。當下正在執行的同步呼叫會先返回，因此實際等待時間可能較長。逾時後整批停止，即使指定 `continue_on_error` 也不交付部分結果。CLI 以非零狀態結束，標準 MCP 的 `isError` 為真。請讀取 `error` 為 `flow_timeout` 的報告，依 `failed_index`、批次原始索引 `failed_row`、選用的 `stopped.stage` 和 `stopped.page` 縮小資料範圍或調整時限。

MCP 可透過 `capabilities.experimental["agenticos/calculateFlow"].timeout` 確認支援情況。使用 `desktop.calculate_flow` 或按需工具時，將 `timeout_ms` 放進序列化前的流程物件。[Codex 的工具時限](https://github.com/openai/codex/blob/main/codex-rs/cli/src/mcp_cmd.rs)以秒設定，若要收到流程逾時報告，請為用戶端額外預留往返時間。[LocalAI 的 stdio 設定](https://localai.io/docs/features/mcp/index.print.html)可沿用[工作台範例](../apps/flow-studio/README.md#codex-與-localai)。

### 將前一步的結果交給下一步

使用 `--local-tool --calculate-flow`，或將相同的 JSON 物件交給 MCP 擴充方法 `agenticos/calculateFlow` 的 `params`。可在初始化回覆的 `capabilities.experimental` 查詢支援狀態。以下範例接續圍棋棋譜試下一手，再重播新棋譜並確認黑棋提了 1 子。

```sh
agenticos --local-tool --calculate-flow --allow board_variation,board_replay <<'JSON'
{
  "calls": [
    {
      "name": "board_variation",
      "arguments": {"record": "go 9 B9 A9", "step": "2", "moves": "A8"}
    },
    {
      "name": "board_replay",
      "arguments": {"record": {"from": 0, "pointer": "/record"}},
      "expect": [{"pointer": "/captures/black", "equals": 1}]
    }
  ]
}
JSON
```

每筆參數可直接給字串，或用 `from` 指定先前的步驟編號（從 0 開始），再以 JSON Pointer 選值。空指標代表整份結果。預設 `format` 為 `text`，可接收字串、數字與布林值。若要傳送物件、陣列或 null，請用 `"format":"json"`。有設定 `steps` 時，引用與 `expect` 都讀取轉換後的 `/text` 或 `/bytes`。

流程先檢查全部工具的權限和引用方向，只允許已登錄的純計算，排除清單優先。每筆都會試算並檢查條件。預設成功時傳回最後一步的 `result`、各步結果大小 `result_bytes` 和完成筆數。步驟失敗會停止並回報 `failed_index` 與 `error`，CLI 同時以非零狀態結束。`dispatched:false` 表示計算沒有經過外部工具派送器。

每次接受 1 至 16 筆，單步解析後的參數與結果各限 64 KiB，所有步驟的結果合計限 256 KiB，工具本身的輸入限制仍適用。中間結果在最後一次引用後釋放。

### 檢查每步與最終輸出的結構

下例先要求文字統計結果含有 `characters`，再指定最後只回傳「字數」。若第一步不符，後續步驟不會執行。若要檢查多個步驟合併以後的物件，用最外層 `output_schema`。省略 `outputs` 時會核對最後一步的完整輸出。

```sh
agenticos --local-tool --calculate-flow --allow text_stats <<'JSON'
{
  "calls":[{"name":"text_stats","arguments":{"text":"測試"},
    "expect":[{"pointer":"","schema":{"type":"object","required":["characters"]}}]}],
  "outputs":{"字數":{"from":0,"pointer":"/characters"}},
  "output_schema":{"type":"object","required":["字數"],"properties":{"字數":{"type":"integer","minimum":1}}}
}
JSON
```

此例的 `result` 為 `{"字數":2}`。將下限改成 3，回報 `output_schema_mismatch`。規格格式會在計算前檢查，最終比對超過工作量時回報 `output_schema_limit`。最終檢查失敗時 `failed_index` 指向最後一步，不會回傳結果或中間欄位。MCP 的 `agenticos/calculateFlow` 與 `desktop.calculate_flow` 使用相同流程，前者在初始化能力的 `outputSchema` 列出欄名和規則。

### 從標準 MCP 工具呼叫

只支援 `tools/list` 和 `tools/call` 的用戶端可以直接選 `desktop.calculate_flow`。在 `arguments.request` 放入整份流程的 JSON 字串。以下為初始化完成後的請求，先計算 137 乘以 2，接著計算結果的字元數，最後只取回 `digits`。

```json
{
  "jsonrpc":"2.0",
  "id":2,
  "method":"tools/call",
  "params":{
    "name":"desktop.calculate_flow",
    "arguments":{
      "request":"{\"calls\":[{\"name\":\"calculate\",\"arguments\":{\"expression\":\"137*2\"}},{\"name\":\"text_stats\",\"arguments\":{\"text\":{\"from\":0,\"pointer\":\"/result\"}}}],\"outputs\":{\"digits\":{\"from\":1,\"pointer\":\"/characters\"}}}"
    }
  }
}
```

成功時 `result.structuredContent.result` 為 `{"digits":3}`，流程報告也會放在文字內容中。請先檢查 `result.isError`。特定步驟失敗時，報告包含從 0 起算的 `failed_index` 及 `error`。若整份請求格式無效，請讀取文字錯誤訊息。

桌面 Agent 已提供這項工具。自行限制工具清單時，須同時允許入口及各步使用的工具，例如 `--mcp --allow desktop.calculate_flow,calculate,text_stats`。按需模式從 `agenticos.search` 查找，再將同一組工具名稱及參數交給 `agenticos.call`。禁止在流程中呼叫另一個流程、讀取主機檔案或執行有副作用的工具。

專用 MCP 方法 `agenticos/calculateFlow` 及 CLI `--calculate-flow` 仍直接接收流程物件。限制 `desktop.calculate_flow` 只控制標準工具入口。如需禁止某項計算，請將對應的子工具列入 `--deny`，所有入口都會檢查子工具的權限。

### 在原生對話串接已取得的結果

在桌面工具目錄或 `agenticos --find-tools` 搜尋「串接工具」，可查到 `desktop.calculate_flow`。本地對話的標準模式與自由發揮都能使用。自由發揮仍由模型自行決定是否查詢工具。可用 `is:checkable` 尋找能在流程內使用的純計算工具。

例如前一步取回日誌的呼叫 ID 是 `tail-1`，其 `stdout` 包含日誌原文。Agent 可把下面物件轉成 JSON 字串交給 `desktop.calculate_flow` 的 `request`。流程讀取原始紀錄，省去在模型參數中重貼整份日誌的步驟。

```json
{
  "calls":[{
    "name":"log_query",
    "arguments":{"request":{
      "json":{"text":null,"level":"error","hours":{},"summary_only":true},
      "bindings":{"/text":{"from":{"call_id":"tail-1","source":"result"},"pointer":"/stdout"}}
    }}
  }],
  "outputs":{
    "錯誤總數":{"from":0,"pointer":"/matched"},
    "每小時錯誤":{"from":0,"pointer":"/hours/bins","each":"/error"}
  }
}
```

- `call_id` 接受本回合的呼叫 ID 或同一對話既有的 `result_ref`。臨時對話只能引用本回合結果。原生對話中的流程回覆保留在當前回合，避免把衍生資料另存一份。
- `source` 為 `result` 時從完整工具回覆依 `pointer` 讀取。若 `stdout` 本身是 JSON 字串，選 `stdout` 可先解析再取欄。空路徑表示整份來源。例如文字統計的 `text` 可直接填 `{"from":{"call_id":"read-1","source":"stdout"},"pointer":"/title"}`。
- 每個來源只解析一次，最後一次使用後釋放。同一呼叫的兩種 `source` 分開計算。每次流程最多引用 16 個來源，原始紀錄合計最多 256 KiB，另有每步 64 KiB 與各工具的輸入限制。超過合計限制回傳 `input_too_large`。
- 找不到、超出對話範圍、私密、失敗、狀態不明或超過單筆轉換上限的紀錄均回傳 `unavailable_result`。來源沒有有效的 JSON 時回傳 `invalid_result_json`。未找到欄位時回傳 `missing_reference`。失敗不會附上原始資料。
- 只有原生對話的直接參數及 JSON 範本的 `bindings` 能使用物件形式的 `from`。`outputs` 仍只能指向本次流程的計算步驟。獨立 CLI 與 MCP 連線包含 `--desktop-agent` 均使用數字步驟索引，不能讀取對話紀錄。

### 把不同步驟的結果填入同一份 JSON 參數

比對兩張不同格式的表格時，可以先在本機轉換成 CSV，再把兩份結果放進 `table_compare` 的 `request`。下例只取回異動筆數 `{"changed":1}`，兩份中間表格都不需要傳回模型。

```sh
agenticos --local-tool --calculate-flow --allow table_tools,table_compare <<'JSON'
{
  "calls": [
    {"name":"table_tools","arguments":{"text":"id\tqty\n01\t3","from":"tsv","to":"csv","action":"convert"}},
    {"name":"table_tools","arguments":{"text":"[[\"id\",\"qty\"],[\"01\",\"4\"]]","from":"json","to":"csv","action":"convert"}},
    {"name":"table_compare","arguments":{"request":{
      "json":{"before":null,"after":null,"keys":["id"]},
      "bindings":{
        "/before":{"from":0,"pointer":"/text"},
        "/after":{"from":1,"pointer":"/text"}
      }
    }}}
  ],
  "outputs":{"changed":{"from":2,"pointer":"/summary/changed"}}
}
JSON
```

- `json` 是物件或陣列。每個 `bindings` 鍵都是範本中的 JSON Pointer，只能指向已存在的 null。每個參數可填 1 至 16 處。例中 `/before` 和 `/after` 來自不同步驟，兩者也可以來自同一步驟。
- 來源使用 `from` 和 `pointer`，保留字串、數字、布林值、物件、陣列和 null 的原始型別。完成後整份範本會序列化成工具要求的字串。插入值不會再次展開。範本外的一般字串參數仍按原方式處理。
- 目標不存在、目標非空值或引用未來步驟時回報 `invalid_reference`。來源缺欄回報 `missing_reference`。展開後仍受單步 64 KiB 及個別工具的限制。
- MCP 用戶端可檢查 `capabilities.experimental["agenticos/calculateFlow"].jsonArguments`。表格轉換、查詢和跨表查找均支援純計算流程，輸入必須直接提供文字。主機檔案讀取不在此流程內。

### 一次取回多步計算的指定欄位

需要前一步的摘要及後一步的統計時，在 `calls` 旁加入 `outputs`。下例先比對庫存，再量測當頁異動明細的 JSON 大小。回覆只帶摘要、明細大小和分頁位置，省去再做一次比對的工作。

```sh
agenticos --local-tool --calculate-flow --allow table_compare,text_stats <<'JSON'
{
  "calls": [
    {"name":"table_compare","arguments":{"request":"{\"before\":\"料號,數量\\n01,2\",\"after\":\"料號,數量\\n01,3\",\"keys\":[\"料號\"]}"}},
    {"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/changes","format":"json"}}}
  ],
  "outputs": {
    "異動統計":{"from":0,"pointer":"/summary"},
    "明細位元組":{"from":1,"pointer":"/bytes"},
    "下一頁":{"from":0,"pointer":"/next_offset"}
  }
}
JSON
```

範例的 `result` 如下。物件、陣列、數字、布林值和 null 都會保留原本的 JSON 型別。

```json
{"下一頁":null,"明細位元組":92,"異動統計":{"added":0,"changed":1,"removed":0,"unchanged":0}}
```

每個輸出欄位用 `from` 指定從 0 起算的步驟，用 `pointer` 擷取通過條件檢查後的值。空指標會回傳該步驟的整份結果。輸出欄位不接受 `format`。若指定 `outputs`，`result` 僅包含指定欄位，`result_bytes` 仍是各步驟原始結果的大小。省略 `outputs` 則維持原有的最後一步輸出。

- 可指定 1 至 16 個欄位。每個欄名最多 64 個 UTF-8 位元組，不能全為空白或包含控制字元。JSON Pointer 最多 256 位元組、32 層。
- 選出的 `result` 以緊湊 JSON 計算，包含欄名及跳脫字元，上限 64 KiB。重複擷取同一份值會重複計入。每一步只保留所選欄位和後續仍需引用的結果。
- 若指定的值不存在，回報 `missing_output`。若累計超限，回報 `output_too_large`。`failed_index` 指向來源步驟，整個流程失敗時不回傳部分結果。格式、索引或指標無效時會在計算前拒絕，MCP 回覆錯誤碼 `-32602`。
- MCP 客戶端可在初始化回覆查看 `capabilities.experimental["agenticos/calculateFlow"].outputs` 是否存在及其限制。

## 逐筆套用同一份流程

在 `batch.pointer` 填入指向 `inputs` 內陣列的 JSON Pointer。每筆都是獨立物件，該次的 `from: "inputs"` 僅讀取當筆資料，步驟索引也從頭計算。可選填 `batch.id`，指定各筆唯一的識別碼。識別碼必須是非空白文字，最多 64 個 UTF-8 位元組且不能含控制字元。

```sh
agenticos --local-tool --calculate-flow --allow calculate <<'JSON'
{
  "batch":{"pointer":"/rows","id":"/name"},
  "inputs":{"rows":[{"name":"第一組","hours":"36 * 8"},{"name":"第二組","hours":"5 + 8"}]},
  "calls":[{"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/hours"}}}],
  "outputs":{"total":{"from":0,"pointer":"/result"}}
}
JSON
```

`result` 依原順序回傳 `[{"index":0,"id":"第一組","result":{"total":"288"}},{"index":1,"id":"第二組","result":{"total":"13"}}]`。省略 `batch.id` 時各筆只含 `index` 和 `result`。每筆分別套用 `input_schema` 和 `output_schema`。

將 `--calculate-flow` 換成 `--plan-flow` 即可只做預檢。MCP 用戶端可檢查 `capabilities.experimental["agenticos/calculateFlow"].batch`。將相同物件放進 `agenticos/planFlow` 或 `agenticos/calculateFlow` 的 `params`，或將它序列化為 JSON 字串，交給標準工具 `desktop.calculate_flow` 的 `arguments.request`。

- 執行前先檢查整批輸入、權限及引用。依賴前面步驟實際結果的條件留到執行時驗證。預檢只列一份共用的 `plan`，頂層 `planned` 和 `max_calls` 是整批的步驟數和呼叫上限。
- 成功時 `batch.completed` 為筆數，頂層 `completed` 為總步數。`result_bytes` 和選用的 `profile` 依範本步驟彙總各筆的用量。
- 預設在某筆失敗時立即停止。回覆的 `failed_row` 及步驟錯誤的 `failed_index` 都從 0 起算。`batch.phase` 為 `preflight` 或 `execute`，不會回傳先前的結果或識別碼。
- 每批 1 至 16 筆，含預留續頁最多 16 次工具呼叫。整份輸入和最終結果陣列各限 64 KiB，所有步驟共用 256 KiB 的結果額度。可將資料拆批並重用同一份 `--template`。

### 使用含表頭的 CSV 與 TSV

省略 `batch.format` 或指定 `json` 時，`batch.pointer` 仍指向物件陣列。指定 `csv` 或 `tsv` 時，指標改為選取一個表格字串。解析後每筆是以表頭為鍵的物件。欄值一律保留為文字，空值為空字串。欄名含斜線或波浪號時，在 JSON Pointer 內要分別寫成 `~1` 或 `~0`。

下方是 `agenticos/planFlow` 或 `agenticos/calculateFlow` 的參數。也可將整份物件序列化為 `desktop.calculate_flow` 的 `arguments.request`。標準工具或按需模式都要授權流程入口及子工具，本例為 `--mcp --allow desktop.calculate_flow,timestamp_zoned`。

```json
{
  "batch": {"pointer": "/資料", "format": "csv", "id": "/編號"},
  "inputs": {"資料": "編號,時間,城市\n001,2026-04-02T15:30:00Z,東京"},
  "calls": [{"name": "timestamp_zoned", "arguments": {
    "from": "rfc3339", "text": {"from": "inputs", "pointer": "/時間"},
    "zone": {"from": "inputs", "pointer": "/城市"}
  }}],
  "outputs": {"當地時間": {"from": 0, "pointer": "/local"}}
}
```

成功時 `result[0].id` 是 `"001"`，`result[0].result.當地時間` 是 `2026-04-03T00:30:00.000+09:00`。回覆的 `batch.format` 和 `batch.columns` 可核對表格格式與欄數。初始化回覆可查詢 `capabilities.experimental["agenticos/calculateFlow"].batch.format`。

- 表格使用 UTF-8，可含開頭的 BOM。第一列須有 1 至 64 個唯一欄名，各最多 64 位元組，不可全為空白或包含控制字元。資料限 1 至 16 筆，各筆欄數須與表頭相同。欄值含分隔符號、引號或換行時，用雙引號包住，內部雙引號寫兩次。
- 預檢先核對表格結構與全體識別碼，再對選中的各筆套用 `input_schema` 和授權檢查。共用設定、條件、逾時、錯誤處理和呼叫上限沿用陣列模式。表頭不占用 `row_indices`，第一筆索引為 0。
- 在命令列的 `--template 範本.json` 後加 `--table`，可直接把表格送到標準輸入。範本須指定單一頂層表格欄位，且不含 `batch.shared`。範本、表格原文及組成的緊湊 `inputs` 各限 64 KiB。使用共用設定或較深的指標時，省略 `--table` 並傳入完整的輸入物件。MCP 一律傳內容，沒有讀取試算表路徑的權限。

### 批次共用設定

需要讓整批商品使用同一個稅率時，將 `batch.shared` 指向 `inputs` 內的獨立物件。下例的 `/a` 讀取當筆金額，`/b` 讀取共用百分比。兩筆各加計 8%，依序得到 `108.00` 和 `270.00`。

```sh
agenticos --local-tool --calculate-flow --allow percentage_calc <<'JSON'
{
  "batch": {
    "pointer": "/items", "id": "/id", "shared": "/rates",
    "shared_schema": {"type":"object","required":["rate"],"properties":{"rate":{"type":"string","minLength":1}}}
  },
  "inputs": {"rates":{"rate":"8"},"items":[{"id":"A","amount":"100"},{"id":"B","amount":"250"}]},
  "calls": [{"name":"percentage_calc","arguments":{"request":{
    "json":{"mode":"adjust","a":null,"b":null},
    "bindings":{"/a":{"from":"inputs","pointer":"/amount"},"/b":{"from":"shared","pointer":"/rate"}}
  }}}],
  "outputs": {"total":{"from":0,"pointer":"/value"}}
}
JSON
```

- `batch.pointer` 和 `batch.shared` 都是從 `inputs` 根物件算起的非空 JSON Pointer。兩條路徑不可相同，也不能互相包含。使用 `--template` 時，路徑與驗證規格寫在範本內，標準輸入只放含有 `items` 和 `rates` 的物件。
- `"from":"inputs"` 只讀當筆資料，`"from":"shared"` 只讀共用物件。兩者可有同名欄位，互不覆蓋。步驟參數、`bindings` 和 `when` 可使用共用來源，`outputs` 仍須取自步驟結果。整份輸入包含共用物件在內最多 64 KiB。
- `batch.shared_schema` 選填，僅在指定 `batch.shared` 時可用。預檢只驗證一次共用設定，各筆仍由 `input_schema` 驗證。共用物件缺失或型別錯誤會得到 `invalid_shared_input`，不符合規格會得到 `shared_schema_mismatch`，檢查超量會得到 `shared_schema_limit`。這三種情況下 `batch.phase` 為 `preflight`，`batch.completed` 為 0，不會標記 `failed_row` 或執行工具。選列與 `continue_on_error` 也適用。
- 以 `--plan-flow` 預檢時，`batch.shared` 為 `true`，引用共用設定的步驟會標示 `"shared":true`。MCP 可從 `capabilities.experimental["agenticos/calculateFlow"].batch.shared` 確認支援。啟動服務時使用 `agenticos --mcp --allow desktop.calculate_flow,percentage_calc`，再把上例的 JSON 物件序列化一次，交給 `desktop.calculate_flow` 的 `arguments.request`。詳見 [Codex 與 LocalAI 設定](../apps/flow-studio/README.md#codex-與-localai)。

### 單筆出錯時繼續

在批次請求的最外層加上 `"continue_on_error":true`，會在整批預檢通過後，逐筆回報執行結果。未設定或指定 `false` 時仍會遇錯即停。使用範本時，這個選項屬於範本，無法由本次的 `inputs` 覆寫。MCP 用戶端可先檢查 `capabilities.experimental["agenticos/calculateFlow"].batch.continueOnError`。

下例刻意讓第二筆除以零，第一、三筆仍會得到結果。命令會先把報告寫到標準輸出，再以非零結束碼結束。

```sh
agenticos --local-tool --calculate-flow --allow calculate <<'JSON'
{
  "batch":{"pointer":"/rows","id":"/name"},
  "continue_on_error":true,
  "inputs":{"rows":[{"name":"A","expr":"8 * 5"},{"name":"B","expr":"1/0"},{"name":"C","expr":"9 + 3"}]},
  "calls":[{"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/expr"}}}],
  "outputs":{"total":{"from":0,"pointer":"/result"}}
}
JSON
```

標準 MCP 工具會回傳 `isError: true`，請從 `structuredContent` 讀取報告。擴充方法 `agenticos/calculateFlow` 直接回傳報告。核對最外層的 `error` 是 `batch_rows_failed` 後，可依 `index` 找回原始資料。下方是此例的 `result` 陣列。

```json
[
  {"index":0,"id":"A","result":{"total":"40"}},
  {"index":1,"error":"invalid_input","failed_index":0},
  {"index":2,"id":"C","result":{"total":"12"}}
]
```

- `ok` 只有全部成功才是 `true`。`batch.completed` 為成功筆數，`batch.failed` 為失敗筆數。頂層 `completed`、`result_bytes` 和 `profile` 只統計完整成功的資料。全部失敗時沒有計時資料。
- 算式無效、預期值不符、執行期間找不到引用或最終輸出不符規格等單筆錯誤，不會阻止下一筆。失敗列不含識別碼、輸入內容或部分輸出。啟用 `failure_context` 後，每個失敗列另有 `stopped`，說明失敗階段、通過的步驟數和適用的頁碼。
- 權限不足、整批預檢失敗、重複識別碼、取消及超過呼叫、頁數或容量限制時，整批停止且不交付任何結果列。失敗列先前讀取的歷史資料和分頁內容仍計入共用額度。

### 只列失敗

完整結果陣列預設上限 64 KiB。若只需檢查整批資料，可在流程最外層加上 `"failures_only":true`。成功列通過檢查後隨即釋放，只把實際回傳列計入該陣列上限。輸入、單一步驟、單筆選取輸出、共用 256 KiB 結果額度、時限和呼叫次數都維持原限制。此模式仍會執行工具和 `expect`、`outputs` 與 `output_schema` 檢查。若只想檢查規格和授權，請改用 `--plan-flow`。

在上一例同時指定 `"failures_only":true` 和 `"continue_on_error":true`，可取得下列欄位。標準 MCP 的 `isError` 仍為 `true`，CLI 仍以非零狀態結束。

```json
{
  "batch":{"rows":3,"completed":2,"failed":1,"omitted":2,"failures_only":true,"continue_on_error":true},
  "result":[{"index":1,"error":"invalid_input","failed_index":0}]
}
```

- `batch.omitted` 為本次省略的成功列數。全部成功時 `result` 為空陣列，`batch.failed` 為 0。若成功列中有條件未成立的步驟，`batch.skipped_by_step` 依步驟順序列出略過次數。`result_bytes` 仍是成功列各步產生的資料量。若有啟用計時，`profile` 仍會累計。
- 預設遇錯即停。此時報告只指出第一筆錯誤的 `failed_row`，不會提供 `result`。權限或額度等整批錯誤仍立即停止。只列失敗不會改變這些規則。
- 使用 `row_indices` 時，清單沿用原始索引。表格標題不算一筆。成功結果未保存，若要取回需再次計算。
- CLI 的 `--failures-only` 可直接啟用這個選項，放在 `--template`、`--table` 之後和 `--allow`、`--deny` 之前。只限批次，提供的 `failures_only` 欄位仍須是布林值。預檢只標示模式，不產生失敗清單。
- 標準工具 `desktop.calculate_flow` 和按需工具 `agenticos.call` 都把選項寫在序列化前的流程物件。擴充方法 `agenticos/calculateFlow` 和 `agenticos/planFlow` 在 `params` 直接使用該欄位。檢查 `capabilities.experimental["agenticos/calculateFlow"].batch.failuresOnly` 可確認支援情形。參考[本機 Codex 與 LocalAI 的 stdio 設定](../apps/flow-studio/README.md#本機-agent-與-mcp)。

從專案根目錄檢查三份範本。以下資料均能全數通過。

```sh
folder=apps/flow-studio/examples
agenticos --local-tool --calculate-flow --template "$folder/prices.json" --table --failures-only --allow percentage_calc < "$folder/prices.tsv"
agenticos --local-tool --calculate-flow --template "$folder/itinerary.json" --table --failures-only --allow timestamp_zoned < "$folder/itinerary.csv"
agenticos --local-tool --calculate-flow --template "$folder/log-times.json" --table --failures-only --allow timestamp_convert < "$folder/log-times.csv"
```

### 只重跑指定列

當回覆的 `error` 為 `batch_rows_failed`，從 `result` 取出有 `error` 的各筆 `index`。保留原始陣列和順序，修正出錯的內容，在請求最外層加上 `row_indices`。下例修正上一節的第二筆，預檢會顯示呼叫上限為一次，實際執行只呼叫一次工具。

```sh
agenticos --local-tool --calculate-flow --allow calculate <<'JSON'
{
  "batch":{"pointer":"/rows","id":"/name"},
  "row_indices":[1],
  "inputs":{"rows":[{"name":"A","expr":"8 * 5"},{"name":"B","expr":"6 * 7"},{"name":"C","expr":"9 + 3"}]},
  "calls":[{"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/expr"}}}],
  "outputs":{"total":{"from":0,"pointer":"/result"}}
}
JSON
```

結果陣列只有 `[{"index":1,"id":"B","result":{"total":"42"}}]`。可將指令換為 `--plan-flow`，核對 `batch.row_indices` 和 `max_calls`。使用 `--template` 時，選取範圍和 `batch` 同樣寫在範本內。MCP 可從 `capabilities.experimental["agenticos/calculateFlow"].batch.rowSelection` 探索此功能，標準工具 `desktop.calculate_flow` 和擴充方法都接受同一份請求。

- 只適用於批次。省略 `row_indices` 會處理整批。指定時必須是非空陣列，每個索引從 0 起算、不得重複或超出原陣列。傳入 `[3,1]` 時仍按第 2、4 筆的順序執行。
- 原始陣列仍限 1 至 16 筆物件，整份輸入上限 64 KiB。若有 `batch.id`，所有識別碼都須有效且唯一。只對選中的資料執行流程預檢、規格驗證、計算和分頁。每次重新檢查工具權限。
- 選列時，`batch.total_rows` 為完整筆數，`batch.rows` 為選中筆數。進度、用量、完成和失敗筆數只統計本次範圍。`failed_row` 和逐筆 `index` 都指向原陣列。
- 每次只交付這次的結果。Agent 如需合併，應先核對範本、列順序和未選資料都未改變，再按原始索引替換舊結果。新增、刪除或重新排序後請重新選列或重跑整批。

## 從每筆結果取出同一欄

在引用中加入 `each`，即可用一個 JSON Pointer 取出陣列中每筆資料的同一欄。若工具分頁回傳，預設只處理當頁。需要接續時可在來源步驟加上 `collect`。下例比對庫存，把每筆異動後的整列交給表格工具，最後只回傳料號及以定位字元分隔的資料。料號中的前導零會保留。

```sh
agenticos --local-tool --calculate-flow --allow table_compare,table_tools <<'JSON'
{
  "calls": [
    {"name":"table_compare","arguments":{"request":"{\"before\":\"id,qty\\n01,2\",\"after\":\"id,qty\\n01,7\\n02,3\",\"keys\":[\"id\"]}"}},
    {"name":"table_tools","arguments":{"action":"convert","from":"json","to":"tsv","text":{"from":0,"pointer":"/changes","each":"/after","format":"json"}}}
  ],
  "outputs": {
    "料號":{"from":0,"pointer":"/changes","each":"/key/0"},
    "更新資料":{"from":1,"pointer":"/text"}
  }
}
JSON
```

回覆中的 `result` 為 `{"料號":["01","02"],"更新資料":"01\t7\n02\t3"}`。

- `pointer` 先指定來源陣列，`each` 再從每個元素取值。順序、重複項、巢狀結構與明確的 null 都會保留。空陣列回傳空陣列。空字串指標表示保留整個元素。
- 直接作為下一步的字串參數時須指定 `"format":"json"`。在 `bindings` 和 `outputs` 中使用時直接保留陣列型別，不填 `format`。兩個指標各自適用 256 位元組及 32 層限制，原有輸入及輸出容量限制不變。
- 來源不是陣列時回報 `projection_type`。任何元素缺少指定欄位，參數引用回報 `missing_reference`，輸出選取回報 `missing_output`。流程停止，不回傳部分資料。例如有刪除列的異動清單，其 `after` 可能是 null，應先擷取 `/key/0` 或整個 `/after`，避免直接索引已刪除的欄位。
- MCP 用戶端可查詢初始化回覆的 `capabilities.experimental["agenticos/calculateFlow"].arrayProjection.targets`。標準工具 `desktop.calculate_flow` 的 `request` 使用相同流程的 JSON 字串。

## 將多頁資料交給下一步

已知工具接受 JSON 字串參數 `request`、以頂層數字 `offset` 續查、最後一頁回傳 `next_offset: null` 時，可在該步驟使用 `collect`。下例每頁讀兩筆日誌，依序取出所有行號，再交給下一步統計。

```sh
agenticos --local-tool --calculate-flow --allow log_query,text_stats <<'JSON'
{
  "calls":[
    {"name":"log_query","arguments":{"request":"{\"text\":\"INFO a\\nERROR b\\nINFO c\",\"limit\":2}"},
     "collect":{"pointer":"/rows","each":"/line","max_pages":3}},
    {"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/items","format":"json"}}}
  ],
  "outputs":{"行號":{"from":0,"pointer":"/items"},"頁數":{"from":0,"pointer":"/pages"},"位元組":{"from":1,"pointer":"/bytes"}}
}
JSON
```

`result` 為 `{"行號":[1,2,3],"頁數":2,"位元組":7}`。同樣可用 `/changes` 與 `/key/0` 取得表格比對的料號，或用 `/tasks` 與 `/id` 取得排程的任務編號。

- `pointer` 必須指向各頁的資料陣列。省略 `each` 會保留整筆資料。從指定的起始位置收集到最後一頁，保留原順序、重複值與 null。開啟日誌前後文時，相鄰頁可能重複列出同一行。
- 完成後該步驟輸出 `items`、`count`、`pages` 與值為 null 的 `next_offset`。每頁依原參數重新計算，只更新 `request.offset`。每頁原始結果均須通過該步的 `expect`，同一步不能指定 `steps`。
- `max_pages` 必填，含第一頁。整份流程按每個收集步驟的頁數上限加上其餘步驟數預算，最多 16 次。超出預算回報 `call_limit`。到達頁數上限仍未讀完時回報 `page_limit`，不交付部分結果。工具缺少續頁欄位或位置沒有前進時回報 `invalid_pagination`。
- 每頁及合併結果各限 64 KiB。每個收集步驟以原始各頁合計和合併結果兩者中較大的數值計入流程的 256 KiB 上限。`result_bytes` 顯示合併結果的大小。若完整資料過大，可用 `each` 只保留需要的欄位。
- MCP 初始化回覆的 `capabilities.experimental["agenticos/calculateFlow"].pagination` 提供支援狀態及限制。標準 MCP 工具 `desktop.calculate_flow` 和按需調用也接受相同流程。

## 保留各頁共用欄位

若每頁都有相同的總計或欄名，可在 `collect.metadata` 指定 1 至 16 個名稱和相對於各頁根節點的 JSON Pointer。每個名稱最多 64 個 UTF-8 位元組，不可空白或含控制字元。下例收集兩頁的異動品號，保留全表統計和欄名各一份。

```sh
agenticos --local-tool --calculate-flow <<'JSON'
{
  "calls": [
    {
      "name": "table_compare",
      "arguments": {
        "request": "{\"before\":\"品號,件數\\nA01,1\\nA02,3\",\"after\":\"品號,件數\\nA01,2\\nA03,5\",\"keys\":[\"品號\"],\"limit\":2}"
      },
      "collect": {
        "pointer": "/changes",
        "each": "/key/0",
        "metadata": {
          "統計": "/summary",
          "欄名": "/columns"
        },
        "max_pages": 2
      }
    }
  ],
  "failure_context": true
}
JSON
```

後續步驟或 `outputs` 可引用 `/metadata/統計/changed` 取得修改筆數 1，或引用 `/items` 取得 `["A01","A02","A03"]`。即使指定非零起始位置，統計範圍仍由來源工具決定，`count` 則只計入本次收集的明細。

第一頁保留指定欄位的 JSON 值，包含 null，後續頁逐一核對，陣列順序也必須一致。任何一頁缺欄會回報 `missing_reference`，值不同則回報 `metadata_mismatch`。請避免指定每頁不同的游標。開啟 `failure_context` 可從 `stopped.page` 得知失敗頁碼，從 1 起算。失敗時不會傳回先前的明細或共用欄位。共用欄位計入合併結果的 64 KiB 上限，省略設定時維持原輸出格式。

## 同一列擷取多個欄位

將 `each` 設成物件，鍵是自訂欄名，值是相對於該筆資料的 JSON Pointer。下例每頁比對一筆庫存，只留下料號、原數量和新數量。每列保有自己的資料，無須另外對齊多個陣列。

```sh
agenticos --local-tool --calculate-flow <<'JSON'
{
  "calls": [{
    "name": "table_compare",
    "arguments": {
      "request": "{\"before\":\"id,qty,note\\n01,2,A\\n02,1,B\",\"after\":\"id,qty,note\\n01,7,X\\n02,3,B\",\"keys\":[\"id\"],\"changed_column\":\"qty\",\"limit\":1}"
    },
    "collect": {
      "pointer": "/changes",
      "each": {"料號":"/key/0","原數量":"/before/1","新數量":"/after/1"},
      "max_pages": 2
    }
  }],
  "outputs": {"庫存異動":{"from":0,"pointer":"/items"}}
}
JSON
```

`result` 會得到下列資料。表格比對保留文字原值，料號的前導零也會保留。

```json
{"庫存異動":[{"料號":"01","原數量":"2","新數量":"7"},{"料號":"02","原數量":"1","新數量":"3"}]}
```

- `each` 可指定 1 至 16 個欄位。每個欄名最多 64 個 UTF-8 位元組，不可為空白或含控制字元。空指標 `""` 表示整筆資料。使用相同指標的不同欄名會各自計入容量。
- `collect`、`outputs`、`bindings` 都保留原本的值與型別。直接當作下一步的文字參數時，使用 `"format":"json"`。既有單一指標寫法保持不變。
- 任一列缺少指定路徑，整個流程會停止，不回傳先前的資料。明確的 null 可保留，但無法繼續取其子欄位。欄名、跳脫字元及分隔符都會計入原有的容量限制。
- MCP 連線可從 `capabilities.experimental["agenticos/calculateFlow"].arrayProjection.namedFields` 確認欄位數及欄名長度上限。標準工具 `desktop.calculate_flow` 與按需調用使用相同語法。

## 依指定欄序取得二維陣列

要把多筆結果交給下一步，且兩端都知道欄位順序時，可把 `each` 設為 JSON Pointer 陣列。以下流程依序取出料號、原數量和新數量，每列只傳值，不重複傳送欄名。

```sh
agenticos --local-tool --calculate-flow <<'JSON'
{
  "calls": [{
    "name": "table_compare",
    "arguments": {
      "request": "{\"before\":\"id,qty\\n01,2\\n02,1\",\"after\":\"id,qty\\n01,7\\n02,3\",\"keys\":[\"id\"],\"limit\":1}"
    },
    "collect": {
      "pointer": "/changes",
      "each": ["/key/0","/before/1","/after/1"],
      "max_pages": 2
    }
  }],
  "outputs": {"庫存異動":{"from":0,"pointer":"/items"}}
}
JSON
```

`result` 會得到以下內容。

```json
{"庫存異動":[["01","2","7"],["02","1","3"]]}
```

- 每列可選 1 到 16 欄，依序保留原始型別、重複欄位和明確的 null。單一欄位用 `["/id"]` 得到單欄二維陣列，用 `"/id"` 則得到一維陣列。
- 指標指向缺少的欄位時整個流程失敗。要保留可能為 null 的整個值，請指向該值本身，例如新增列的 `/before`。若改用 `/before/1` 則無法取得值。
- `collect`、`outputs`、`bindings` 與直接參數皆可使用。直接傳給字串參數時指定 `"format":"json"`。每個重複欄位都計入容量。
- 可從 MCP 初始化回覆的 `capabilities.experimental["agenticos/calculateFlow"].arrayProjection.orderedFields` 確認支援狀態。標準工具 `desktop.calculate_flow` 和按需呼叫沿用相同語法。

## 本機生圖的執行錯誤

`local_image_generate` 的參數預檢通過後，執行時仍可能遇到以下情況。標準 MCP 和按需調用都會回傳 `isError: true`，並在 `structuredContent` 提供 `code`、`error` 與 `hint`。CLI 以非零狀態結束並顯示原因和建議。

| 代碼 | 建議處理 |
| --- | --- |
| `chat_source_access` | 檢查原圖是否存在、桌面帳號是否能讀取，或重新貼上。缺檔也會出現這個代碼。 |
| `chat_source_invalid` | 確認原圖完整，為 PNG、JPEG 或 WebP，大小不超過 32 MiB，長寬各不超過 8192 像素。 |
| `out_of_memory` | 用 `gpu_status` 和 `memory_status` 檢查顯存及主機記憶體。可釋放閒置模型、等待自動卸載或選擇較小的模型與尺寸。 |

自由發揮模式會提示顯存不足時可用的工具。初始工具仍只有 `desktop.list_tools` 和 `desktop.find_tools`，是否使用由模型決定。可用 `cli.local_ai_pool_status` 查詢本站的卸載能力。也能在工具目錄用「顯存不足」「釋放 GPU 記憶體」或「切換生圖模型」搜尋。

`free_mib` 與 `total_mib` 表示推論卡的可用與總顯存，包含其他程序造成的影響。獨立推論服務沿用桌面的 GPU 取樣器，`vram_free_source=estimated` 表示由總量減掉用量估算。無法唯一識別裝置或無權讀取時，數值可為 `null`。查詢不會載入模型。`configured_model` 代表設定，`text`、`image` 只列已確認常駐的模型。無法手動卸載時，仍可能讀得到顯存。

| 查詢結果 | 可採取的操作 |
| --- | --- |
| `available=true`、`busy=false` | 在 `release_targets` 內選擇不需要的模型類別，傳給 `cli.local_ai_pool_release` 的 `target`。共用池可選 `text`、`image` 或 `all`，Strata 只接受 `all`。 |
| `busy=true` | 工作正在執行或排隊，卸載不會排隊等候。以操作回覆的 `released` 確認已卸載項目，空清單不可解讀為已釋放。 |
| `available=false` | 目前無手動卸載權限或介面。`idle_unload_seconds` 若有值，是連續閒置多久後自動卸載，並非剩餘秒數。 |

也可以用 `cli.provider_profile` 確認已安裝的生圖模型，透過 `cli.local_image_generate` 的 `request.model` 與 `request.size` 切換當次設定，不更改預設模型。下一次本機對話可能再次載入文字模型。

其他錯誤可能只有文字說明。這三種錯誤回覆不包含原圖路徑、提示詞或預覽。

## 讀取字串中的 JSON

當工具回傳的 `text` 本身是一段 JSON，可先用 `pointer` 選到字串，再用 `json_pointer` 取出內層欄位。空指標 `""` 會讀取整份內層文件。省略 `json_pointer` 就保留原字串。適用於一般參數、`bindings` 與具名 `outputs`。如有 `each`，在解開內層文件之後套用。

```sh
agenticos --local-tool --calculate-flow <<'JSON'
{
  "calls":[{"name":"json_tools","arguments":{"mode":"compact","text":"{\"items\":[{\"id\":1,\"qty\":3},{\"id\":2,\"qty\":4}]}"}}],
  "outputs":{"數量":{"from":0,"pointer":"/text","json_pointer":"/items","each":"/qty"}}
}
JSON
```

上例的 `result` 為 `{"數量":[3,4]}`。預檢會檢查指標語法，實際取得資料後才檢查內容。一個引用只解開一層，內層文字限 64 KiB。若選到的值不是字串，會回報 `embedded_json_type`。無法解析、重複鍵、過深或數字會失去精度時回報 `invalid_embedded_json`。未取得指定欄位時，依階段回報 `missing_reference` 或 `missing_output`。失敗時不交付部分結果。MCP 的流程能力欄位 `embeddedJson` 可用來辨識支援此設定的版本。
