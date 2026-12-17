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
