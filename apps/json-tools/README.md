# JSON 工具

在「應用程式庫」的「開發工具」開啟 JSON 工具。將一份 JSON 貼到原文區，按「驗證」檢查語法，按「縮排」或「壓縮」產生可複製的結果。Ctrl + Enter 或 ⌘ + Enter 可快速縮排。原文保留在目前視窗，關閉前請自行儲存需要的內容。

## 從範例推導 JSON Schema

把一份 API 回覆或工具輸出貼到原文區，按「推導 JSON Schema」。若要為多筆回覆建立同一份規格，按「JSONL」後使用「JSONL · 推導 JSON Schema」，每個非空白行填一筆完整 JSON。兩者分別對應整份文件與單筆紀錄。

```sh
printf '%s\n' '[{"id":1,"tag":"a"},{"id":2}]' | agenticos --json-tools infer-schema
printf '%s\n' '{"id":1,"tag":"a"}' '{"id":2}' | agenticos --json-tools infer-schema-jsonl
agenticos --local-tool json_tools '{"mode":"infer-schema","text":"[1,null,2.5]"}'
```

第一個指令產生陣列規格，第二個產生以下單筆物件規格。兩筆都有 `id`，只有第一筆有 `tag`，所以只要求 `id`。

```json
{
  "properties": {"id": {"type": "integer"}, "tag": {"type": "string"}},
  "required": ["id"],
  "type": "object"
}
```

- 同一位置的物件合併欄位。只有每個物件都含有的欄位才會列為必填。明確出現的 `null` 算一種型別，與缺少欄位分開處理。
- 所有陣列元素共用一份 `items`。樣本中的陣列若全部為空，規格不限制元素型別。整數字面值推導為 `integer`，含小數點或指數時用 `number`，兩者並存時合併為 `number`。
- 不限制新欄位，不推測列舉值、長度、範圍或欄位間的關聯。輸出保留欄名，動態鍵可能含敏感資料。分享或套用前請確認欄名、必填條件與型別。
- CLI 與桌面原文上限 1 MiB，最多 20 層容器、4096 個不同位置的欄位，不接受同一物件內重複的鍵。JSONL 會略過空白行並採用原始行號回報錯誤。

MCP 呼叫 `json_tools` 時將 `mode` 設為 `infer-schema` 或 `infer-schema-jsonl`，`text` 填入原文。將回覆的 `text` 解析成 JSON 物件後，可放進 `output_check` 的 `schema` 或 Agent 流程工作台的 `output_schema`。各工具另有請求和結果容量限制。使用 `--transform` 時可指定 `[{"op":"json","mode":"infer-schema"}]`。

## 百分位數

將一組延遲時間或檔案大小貼到原文區，在「陣列操作」選「百分位數 P50–P99」。結果列出樣本筆數、P50、P90、P95 和 P99。輸入須為非空數字陣列，所有數值應使用相同單位。

例如 10 筆請求的延遲時間依序為 1 至 10 毫秒，P50 為 5，P90 為 9，P95 和 P99 都是 10。計算時先按數值升冪排列，將百分比乘上筆數並向上取整，從第 1 筆開始取值。偶數筆的 P50 取中間偏小的樣本。等值資料保持原順序，輸出保留原始數字寫法。

```sh
printf '%s' '[10,2,8,4,5,6,7,3,9,1]' | agenticos --json-tools percentiles
agenticos --local-tool json_tools '{"mode":"percentiles","text":"[10,2,8,4,5,6,7,3,9,1]"}'
```

MCP 的 `json_tools` 和 `--transform` 的 `json` 步驟同樣接受 `percentiles`。

## 數值範圍

貼上數字陣列，在「陣列操作」選擇「數值範圍」，就能找到最大值、最小值及它們在原文中的位置。索引從 0 起算。等值時保留第一筆的寫法和位置，例如 `1.00` 和 `1e0`。空陣列、文字、布林值和 `null` 都會回報錯誤。

```sh
printf '%s' '[12,3.50,8,3.5]' | agenticos --json-tools number-range
agenticos --local-tool json_tools '{"mode":"number-range","text":"[12,3.50,8,3.5]"}'
```

結果為 `{"count":4,"min":3.50,"min_index":1,"max":12,"max_index":0}`。本機 MCP 的 `json_tools` 與 `--transform` 的 `json` 步驟也接受 `number-range`。原始輸出保留數字精度，後續若用浮點數解析，仍可能產生捨入誤差。

## 陣列排序

在「陣列操作」選擇「升冪排序」或「降冪排序」。升冪先列 `null`、`false`、`true`，再依數值排列數字，最後按 Unicode 碼點排列字串。降冪使用相反順序。兩種模式都會保留等值項目的原始順序和寫法，例如 `1.0`、`1e0` 和 `1`。帶引號的數字仍是字串。若陣列內含物件或子陣列，請先取欄或展平陣列。

```sh
printf '%s' '[10,1.0,2,1e0]' | agenticos --json-tools sort-asc
agenticos --local-tool json_tools '{"mode":"sort-desc","text":"[10,1.0,2,1e0]"}'
```

第一筆輸出 `[1.0,1e0,2,10]`，第二筆結果為 `[10,2,1.0,1e0]`。本機 MCP 的 `json_tools` 與 `--transform` 的 `json` 步驟都接受這兩個模式。

### 依排序結果找回原始紀錄

若 API 分別回傳請求名稱與耗時，可將耗時陣列貼入原文，在「陣列操作」選擇「降冪排序索引」。例如名稱是 `["搜尋","下載","登入"]`，耗時是 `[85,210,85]`，結果 `[1,0,2]` 表示下載最慢，搜尋與登入耗時相同且保留原順序。索引從 0 起算，原文不會被改寫。

```sh
printf '%s' '[85,210,85]' | agenticos --json-tools argsort-desc
agenticos --local-tool json_tools '{"mode":"argsort-asc","text":"[85,210,85]"}'
```

兩種模式沿用陣列排序的比較規則，支援 CLI、本機 MCP 和 `--transform` 的 `json` 步驟。空陣列會回傳 `[]`。

## 展平陣列

貼上多頁 API 回應後，從「陣列操作」下拉選單選擇深度。兩種操作都要求最外層是陣列，並保留原文供再次操作。

| 操作 | 模式 | 輸入 `[[1,2],[],[3,[4]],{"ids":[5,6]}]` 的結果 |
| --- | --- | --- |
| 展平一層 | `flat` | `[1,2,3,[4],{"ids":[5,6]}]` |
| 展平全部 | `flat-deep` | `[1,2,3,4,{"ids":[5,6]}]` |

程式會依原順序移除指定層數的陣列外框，遇到物件就保留完整內容。展平範圍內的空陣列不產生項目。數字字面值、字串跳脫、重複鍵及重複資料都會保留。若需要每個值的 JSON Pointer，請使用「展開路徑」或 `flatten`。

```sh
agenticos --json-tools flat 回應.json
printf '%s' '[[{"id":1}],[{"id":2}]]' | agenticos --transform '[{"op":"json","mode":"flat"},{"op":"select","pointer":"/1/id"}]'
agenticos --local-tool json_tools '{"mode":"flat-deep","text":"[[1],[[2]],3]"}'
```

第二個範例會先合併兩頁資料，再取出第二筆的 `id`，結果為 `2`。本機 MCP 的 `json_tools` 使用相同的 `mode` 和 `text` 參數。

## 批次轉換鍵名

將 API 回傳資料貼到原文區，從「鍵名」選單選擇命名格式。JSONL 面板也提供相同操作。轉換會深入陣列和物件，保留原欄位順序、數字精度、字串內容和 null 值。

```sh
printf '%s' '{"HTTPServer2ID":9007199254740993,"users":[{"full_name":"Lin"}]}' | agenticos --json-tools camel-keys
agenticos --json-tools snake-keys-jsonl 紀錄.jsonl
agenticos --local-tool json_tools '{"mode":"snake-keys","text":"{\"userID\":12}"}'
printf '%s' '{"users":[{"first_name":"Lin"}]}' | agenticos --transform '[{"op":"json","mode":"camel-keys"},{"op":"select","pointer":"/users/0/firstName"}]'
```

第一個指令輸出 `{"httpServer2Id":9007199254740993,"users":[{"fullName":"Lin"}]}`。MCP 的 `json_tools` 參數為 `mode` 和 `text`。CLI、MCP 與轉換流程使用相同的模式名稱。逐行處理時加上 `-jsonl`，例如 `kebab-keys-jsonl`。

| 鍵名格式 | 模式 | 原始鍵名 `HTTPServer2ID` 的轉換結果 |
|---|---|---|
| camelCase | `camel-keys` | `httpServer2Id` |
| snake_case | `snake-keys` | `http_server2_id` |
| PascalCase | `pascal-keys` | `HttpServer2Id` |
| kebab-case | `kebab-keys` | `http-server2-id` |
| SCREAMING_SNAKE_CASE | `constant-keys` | `HTTP_SERVER2_ID` |

鍵名可帶前後底線，中間須以英文字母開頭、英數結尾，允許空格、連字號和底線分隔。其他名稱如 `中文名稱`、`db.host` 和 `/a/B` 保留原樣。大小寫、縮寫和分隔符號經正規化後，反向轉換可能無法還原原名。

同一個物件中若有重複鍵，或轉換後鍵名相同，例如 `user_id` 與 `userId`，整批不輸出。JSONL 會略過空白行，錯誤行號仍依原始檔案計算。不同記錄可共用相同鍵名。

## 移除 null 欄位

按「移除 null 欄位」可遞迴清理物件。切到 JSONL 面板可逐筆處理，略過空白行。根值和陣列中的 `null` 會保留，避免改變紀錄數或索引。空字串、字串 `"null"`、零、`false`、空物件及空陣列也會保留。若任一行無效，整批不輸出，並回報原始行號。

```sh
printf '%s' '{"a":null,"b":[null,{"x":null,"y":0}]}' | agenticos --json-tools strip-nulls
agenticos --json-tools strip-nulls-jsonl 紀錄.jsonl
agenticos --local-tool json_tools '{"mode":"strip-nulls","text":"{\"a\":null,\"b\":0}"}'
```

第一個範例會輸出 `{"b":[null,{"y":0}]}`。MCP 的 `json_tools` 與資料流程的 `json` 步驟均支援這兩種模式。

## 分頁讀取長欄位

執行 `agenticos --json-tools page /items 1 資料.json`，可直接讀取 `items` 的第一頁，省略檔名則從標準輸入讀取。頁碼從 1 開始，空路徑選取整份文件。每頁約 1.5 KiB，保留原始數字、鍵序與值內空白。路徑命中重複鍵、找不到欄位或頁碼越界時，指令會回報錯誤。

本機 MCP 工具 `json_pointer_page` 接受 JSON 原文 `text`、JSON Pointer `pointer` 和頁碼字串 `page`。依 `next_page` 繼續讀到 `null`，或指定 `pages` 顯示的末頁。請依序串接各頁的 `chunk` 字串，再將完整結果解析為 JSON。

## 依欄位排名

在「批次取欄」選「依欄位排名」，指定數字或文字、升冪或降冪，以及要保留的筆數。可讀取 JSON 陣列或 JSONL。若每筆內含陣列，在陣列路徑填入 `/items` 等 JSON 指標，就能把各筆的子列合併排名。同分時保留原始順序。

以下範例取出 `n` 最大的一筆。

```sh
printf '%s\n' '[{"n":2},{"n":10}]' | agenticos --json-tools rank desc 1 /n
```

JSONL 改用 `rank-jsonl`。本機 MCP 可呼叫 `json_rank`，傳入 `text`、`from`（`array` 或 `jsonl`）、`rows_pointer`（根層填空字串）、`pointer`（例如 `/n`）、`order`（`asc`、`desc`、`text-asc` 或 `text-desc`）和 `limit`（例如 `"10"`）。

排名只保留前 1 至 4096 筆候選列，仍會檢查所有列。輸入與輸出各限 256 KiB。數字排名支援整數、小數和對應的數字字串，排名欄位不接受指數記法。

### 分組排名

在「依欄位排名」勾選「分組排名」。例如把排序欄位設為 `/ms`，分組欄位設為 `/部門`，選「數字由大到小」，每組取 1 筆，即可找出各部門耗時最長的記錄。「產生步驟」會一併輸出分組欄位，供 Agent 重複使用。

```sh
printf '%s\n' '{"部門":"設計","ms":3}' '{"部門":"工程","ms":12}' '{"部門":"設計","ms":9}' '{"部門":"工程","ms":5}' | agenticos --json-tools rank-jsonl desc 1 /ms --group /部門
```

回傳 `[{"部門":"設計","ms":9},{"部門":"工程","ms":12}]`。群組依首次出現的順序排列，JSONL 跨行共用排名。分組欄位留空時使用整筆純量。分組值不可是物件或陣列，數字與字串分開處理，全部組別合計最多 4096 筆。取消勾選後會回到全體排名。

本機 MCP 使用 `json_rank_grouped`，在 `json_rank` 的參數之外加上 `group_pointer`，例如 `"/部門"`。

## 物件與表格互轉

「物件轉表格」以第一筆物件的鍵名作為表頭，後續每筆依表頭順序對齊。「表格轉物件」使用第一列作為欄名，將每列資料還原為一筆物件。兩者都保留大整數、數字寫法、巢狀內容與空值。

```sh
printf '%s' '[{"姓名":"林","分數":90},{"分數":82,"姓名":"陳"}]' | agenticos --json-tools to-matrix
printf '%s' '[["姓名","分數"],["林",90],["陳",82]]' | agenticos --json-tools from-matrix
```

第一行的輸出就是第二行的輸入。CLI、MCP 的 `json_tools` 和 `--transform` 的 `json` 步驟共用這兩個模式。空陣列雙向皆回傳 `[]`。其餘輸入須有至少一筆資料，各筆欄名集合相同，表格各列等寬。欄名須為不重複的字串，最多 4096 欄。缺欄時請明確填入 `null`。

## 列與欄互轉

「列轉欄」把 `[{"甲":1,"乙":null},{"乙":3,"甲":2}]` 轉成 `{"甲":[1,2],"乙":[null,3]}`。「欄轉列」依欄名順序重建每筆物件。第一列決定欄序和欄名的跳脫寫法。數值原文、巢狀內容和明確填入的 `null` 都會保留。

每列須有相同欄位，欄名不可重複，最多 4096 欄。各欄須為非空且等長的陣列。空資料以 `[]` 和 `{}` 互轉。缺欄、空物件列或空欄陣列會顯示錯誤，以免遺失筆數或欄名。輸入上限為 1 MiB，輸出上限為 4 MiB。

```sh
agenticos --json-tools to-columns < rows.json
agenticos --json-tools from-columns < columns.json
agenticos --transform '[{"op":"json","mode":"to-columns"}]' < rows.json
```

本機 MCP 可呼叫 `json_tools`，在 `text` 傳入 JSON 字串，`mode` 選用 `to-columns` 或 `from-columns`。

## 逐項配對

在「比對 / 合併」選擇「逐項配對」，分別貼上 `["名稱","數量"]` 和 `["鉛筆",12]`，按 Ctrl 或 ⌘ + Enter 即可得到 `[["名稱","鉛筆"],["數量",12]]`。若第一份陣列全是字串，還可以使用「鍵值對 → 物件」。

兩份陣列必須等長，空陣列配對得到 `[]`。配對保留重複項目、原始數字和巢狀內容，結果最多 128 層。命令列每份輸入上限 1 MiB，本機工具與 MCP 的 `json_zip` 接受 `text`、`right` 兩個字串，各最多 32 KiB。

```sh
agenticos --json-tools zip names.json values.json
printf '%s' '{"names":["名稱","數量"],"values":["鉛筆",12]}' | agenticos --transform '[{"op":"json_zip","pointer":"/names","right":{"pointer":"/values"}},{"op":"json","mode":"from-entries"}]'
```

## 物件與鍵值對互轉

按「物件 → 鍵值對」把最外層物件轉成陣列，每一項依序放入鍵名和值。按「鍵值對 → 物件」可反向轉換。這適合核對同名欄位或將物件交給陣列工具處理。例如 `{"a":1,"a":2}` 會得到 `[["a",1],["a",2]]`。

兩個方向都保留鍵名順序、重複鍵、字串跳脫寫法和數值原文，只移除字串外的排版空白。反向轉換的每一項必須正好有兩個元素，第一個必須是字串。若接收端會合併同名鍵，請保留鍵值對陣列。物件轉成鍵值對會增加一層巢狀，輸出最多 128 層。

```sh
printf '%s' '{"a":1,"a":2}' | agenticos --json-tools entries
printf '%s' '[["a",1],["a",2]]' | agenticos --json-tools from-entries
printf '%s' '{"a":1,"b":2}' | agenticos --transform '[{"op":"json","mode":"entries"},{"op":"json","mode":"reverse"},{"op":"json","mode":"from-entries"}]'
agenticos --local-tool json_tools '{"mode":"from-entries","text":"[[\"a\",1],[\"a\",2]]"}'
```

第三個範例會將欄位順序反轉，得到 `{"b":2,"a":1}`。本機 MCP 工具 `json_tools` 使用相同的 `mode` 與 `text` 參數。

## 依鍵值比對紀錄

在「比對 / 合併」選擇「依鍵值比對」，依序貼上舊資料與新資料。若最外層是陣列，「陣列路徑」留白即可。若資料放在物件的 `items` 欄位，填入 `/items`。

「識別欄位」可填 `/id`，也能用 `["/pid","/start_ticks"]` 組合兩到四個欄位。直接比對字串或整數陣列時，將識別欄位留白。字串 `"1"` 和整數 `1` 視為不同的鍵。整數範圍為 −2⁶³ 至 2⁶⁴−1。每份輸入上限 32 KiB，識別值缺漏、重複或格式不符時會停止比對。

例如將 `[{"id":1,"qty":3},{"id":2,"qty":5}]` 和 `[{"id":2,"qty":5},{"id":1,"qty":7}]` 依 `/id` 比對，結果只有一筆變更。第一筆紀錄移到第二個位置，`pointer` 是 `/qty`，整數差額 `integer_delta` 用字串 `"4"` 表示。單純調換順序不列為變更。

桌面以 JSON 陣列列出差異，Agent 可用 `json_compare_records` 分頁讀取。預覽值超過 128 位元組時只顯示型別，可按 `row` 的新舊索引與相對路徑回查原文。

## 比對兩份陣列

在「比對 / 合併」選擇集合運算，貼上兩份 JSON 陣列後按「預覽結果」。切換集合運算或「串接陣列」會沿用同一份第二陣列。例如原文是 `[3,1,1,2]`，第二份是 `[2,4,3]`。

| 選項 | CLI 與 MCP 的模式 | 結果 |
| --- | --- | --- |
| 聯集 | `union` | `[3,1,2,4]` |
| 交集 | `intersection` | `[3,2]` |
| 原文獨有 | `difference` | `[1]` |
| 僅單邊出現 | `symmetric-difference` | `[1,4]` |

四種運算都依出現順序保留首筆，先看原文，再看第二份。比對方式與「資料去重」相同，忽略物件鍵序與字串外空白，保留陣列順序。數字 `1`、`1.0` 和字串 `"1"` 視為不同項目。

```sh
agenticos --json-tools intersection first.json second.json
agenticos --local-tool json_set '{"mode":"difference","text":"[3,1,1,2]","right":"[2,4,3]"}'
echo '{"a":[3,1,1,2],"b":[2,4,3]}' | agenticos --transform '[{"op":"json_set","mode":"symmetric-difference","pointer":"/a","right":{"pointer":"/b"}}]'
```

桌面與 `--json-tools` 每份陣列最多 1 MiB，其中一份檔名可用 `-` 讀取標準輸入。本機 MCP 的 `json_set` 與 `--local-tool` 參數相同，`text`、`right` 各接受最多 32 KiB 的 JSON 字串。資料流程每步輸入與結果各限 256 KiB。

## 串接陣列

在「比對 / 合併」選擇「串接陣列」。貼上兩份 JSON 陣列，按「預覽結果」即可依序接起來。只移除最外層的分界與字串外空白，重複項目、巢狀陣列及大整數均保留。例如 `[1,2]` 接 `[2,[3]]` 會得到 `[1,2,2,[3]]`。原本的「合併」仍依 JSON Merge Patch 規則替換陣列。

```sh
agenticos --json-tools concat first.json second.json
agenticos --local-tool json_concat '{"text":"[1,2]","right":"[2,[3]]"}'
echo '{"a":[1,2],"b":[2,3]}' | agenticos --transform '[{"op":"json_concat","pointer":"/a","right":{"pointer":"/b"}},{"op":"json","mode":"unique"}]'
```

桌面與 `--json-tools` 每份輸入上限為 1 MiB。本機 MCP 工具 `json_concat` 的 `text` 和 `right` 各接受最多 32 KiB 的 JSON 字串。資料流程的每步輸入及結果上限為 256 KiB。

Agent 要合併兩頁已取得的工具結果，可用 `transform_tool_result` 將第一頁的呼叫 ID 傳給 `call_id`，並把以下陣列序列化為 `steps` 字串。將 `page2` 換成同一對話的第二頁呼叫 ID 或已保存的 `result_ref`。兩頁各取 `/rows`，再擷取每列的 `id`。一般 CLI 與 MCP 資料流程不接受呼叫 ID。

```json
[{"op":"json_concat","pointer":"/rows","right":{"call_id":"page2","pointer":"/rows"}},{"op":"pluck","pointer":"/id"}]
```

## 反轉紀錄順序

貼上 JSON 陣列後按「反轉順序」，或展開「JSONL」按「JSONL · 反轉順序」。若日誌原本依時間由舊到新排列，就能先看最新紀錄。這項操作只反轉最外層的順序，保留重複紀錄、物件鍵序、巢狀陣列和數值原文。輸出會移除字串外的排版空白，JSONL 會略過空白行。遇到無效資料時會指出原始行號，整批不輸出。

```sh
printf '%s\n' '[1,[2,3],4,4]' | agenticos --json-tools reverse
agenticos --json-tools reverse-jsonl events.jsonl
agenticos --transform '[{"op":"json","mode":"reverse-jsonl"},{"op":"json","mode":"unique-jsonl"}]' < events.jsonl
```

第一行輸出 `[4,4,[2,3],1]`。第三行先反轉再去重，重複紀錄保留原檔最後一次出現的那筆。MCP 使用 `json_tools`，將原文放入 `text`，`mode` 選 `reverse` 或 `reverse-jsonl`。

## 統計出現次數

貼上 JSON 陣列後按「出現次數」。若每行一筆，展開「JSONL」再按「JSONL · 出現次數」。兩種輸入都會產生 JSON 陣列，依次數由高到低排列，次數相同時依首次出現順序排列。比對規則與資料去重相同，保留第一筆的鍵序和原始數值寫法。空陣列或全空白的 JSONL 會得到 `[]`。

```sh
printf '%s\n' '["等待","成功","成功"]' | agenticos --json-tools frequency
agenticos --json-tools frequency-jsonl events.jsonl
agenticos --transform '[{"op":"json","mode":"frequency-jsonl"}]' < events.jsonl
```

第一行輸出 `[{"value":"成功","count":2},{"value":"等待","count":1}]`。MCP 使用 `json_tools`，將原文放入 `text`，`mode` 選 `frequency` 或 `frequency-jsonl`。

## 移除重複資料

貼上 JSON 陣列後按「資料去重」。若每行各有一筆 JSON，展開「JSONL」再按「JSONL · 資料去重」。狀態列會顯示處理前後的筆數，結果區保留每組第一筆資料的鍵序與各筆出現的先後順序。原文不會被覆寫。

比對會忽略字串外的空白和物件鍵序，包括巢狀物件。陣列元素順序、重複鍵的相對順序、數字和字串的原始寫法都會保留。例如 `1` 與 `1.0`、`"a"` 與 `"\u0061"` 會分別保留。JSONL 略過空白行，資料錯誤時回報原始行號，不輸出部分結果。

```sh
printf '%s\n' '[{"b":2,"a":1},{"a":1,"b":2},3,3]' | agenticos --json-tools unique
agenticos --json-tools unique-jsonl records.jsonl
agenticos --transform '[{"op":"json","mode":"unique-jsonl"}]' < records.jsonl
```

第一行輸出 `[{"b":2,"a":1},3]`。MCP 使用 `json_tools`，將原文放入 `text`，`mode` 使用 `unique` 或 `unique-jsonl`。若要檢查單一物件內是否出現同名鍵，請使用 `duplicates` 或 `duplicates-jsonl`。

## 將帶註解的設定檔轉為 JSON

貼上 JSONC 後按「JSONC → JSON」。轉換會移除檔案開頭的 UTF-8 BOM、`//` 行註解、`/* … */` 區塊註解，以及陣列或物件最後一項後的逗號。結果通過 JSON 語法檢查後才會縮排顯示。原文保持不變，網址、字串內的註解符號、同名鍵與數值原文都會保留。

```sh
agenticos --json-tools from-jsonc settings.jsonc
```

本機 MCP 呼叫 `json_tools` 時可傳入下列參數。

```json
{"mode":"from-jsonc","text":"{\n  // 本機偏好\n  \"fontSize\": 16,\n  \"tabs\": [2, 4,],\n}"}
```

若要直接取得其中的欄位，可以在轉換管線中接續 JSON Pointer。

```sh
agenticos --transform '[{"op":"json","mode":"from-jsonc"},{"op":"select","pointer":"/tabs"}]' settings.jsonc
```

一般「驗證」仍要求標準 JSON。轉換不支援單引號、未加雙引號的鍵名、巢狀區塊註解或缺少元素的陣列。遇到未結束的區塊註解會回報錯誤，不會輸出部分內容。

## 欄位分析

貼上 JSON 物件陣列後按「欄位分析」。日誌可從「JSONL」選「JSONL · 欄位分析」。結果按欄位第一次出現的順序排列，每頁最多 100 欄。混用多種非空型別時，型別欄會以強調色標示。按「JSON」可查看原始報表，按「複製」會複製所有頁面的 JSON。

```sh
printf '%s' '[{"id":1,"note":null},{"id":"02"},{}]' | agenticos --json-tools profile
agenticos --json-tools profile-jsonl events.jsonl
```

第一個範例有三筆資料。`id` 在第三筆缺欄，前兩筆分別是數字和字串。`note` 只有第一筆明確填入 `null`，另外兩筆都缺欄。

| 欄名 | 缺欄 | null | 型別與筆數 |
| --- | ---: | ---: | --- |
| id | 1 | 0 | number × 1, string × 1 |
| note | 2 | 1 | — |

MCP 工具 `json_tools` 接受下列參數。回傳的 `text` 是 JSON 報表，包含總筆數 `records` 與欄位清單 `fields`。在 `--transform` 流程中可用 `{"op":"json","mode":"profile-jsonl"}`。

```json
{"mode":"profile","text":"[{\"id\":1,\"note\":null},{\"id\":\"02\"},{}]"}
```

只統計第一層欄名和型別，不列出原始值。巢狀物件及陣列各算一格。每份資料最多 4,096 種欄名。同一筆若有解碼後相同的第一層欄名，整份分析會停止。JSONL 會略過空白行，錯誤仍以原始行號顯示。

## 搜尋鍵名

只知道欄位名稱時，在「JSON Pointer」下拉選單切換到「搜尋鍵名」，輸入 `id` 後按 Enter。切回 JSON Pointer 時會保留先前的路徑。

```sh
printf '%s' '{"id":1,"items":[{"id":9007199254740993}]}' | agenticos --json-tools find-key id
```

結果包含兩個符合的欄位。

```json
[
  {"pointer":"/id","value":1},
  {"pointer":"/items/0/id","value":9007199254740993}
]
```

搜尋會遞迴走訪物件與陣列，完整比對解碼後的鍵名，區分大小寫。空字串只會匹配空鍵名，數字鍵名不會匹配陣列索引。符合的欄位依原文順序列出，保留重複鍵、數字原文和完整的容器內容。查無結果時回傳 `[]`。巢狀欄位同名時，父項與子項均會列出，輸出超過 4 MiB 會停止。

本機 MCP 工具 `json_find_key` 接受 `text` 和 `key`，結果的 `text` 是上述 JSON 陣列的文字。也可在轉換流程加入 `{"op":"json_find_key","key":"id"}`。

## 展開路徑

不知道欄位藏在哪一層時，按「展開路徑」。每列都有一個 JSON 指標 `pointer` 和對應的 `value`。複製指標到「取值」即可查詢原文。下例的第一個指標為 `/items/0/id`，第二個為 `/items/0/tags`。

```sh
printf '%s' '{"items":[{"id":9007199254740993,"tags":[]}]}' | agenticos --json-tools flatten
agenticos --local-tool json_tools '{"mode":"flatten","text":"{\"items\":[{\"id\":9007199254740993,\"tags\":[]}]}"}'
```

本機 MCP 透過 `json_tools` 傳入相同參數。轉換流程可使用 `{"op":"json","mode":"flatten"}`。

結果依原文順序列出字串、數字、布林值、`null`、空陣列與空物件。根節點的指標是空字串，空鍵名則使用 `/`。鍵名中的 `~` 和 `/` 分別寫成 `~0` 和 `~1`。同名鍵的各筆資料都會列出，若要用指標取值，請先以「找重複鍵」確認路徑沒有歧義。展開後超過 4 MiB 會停止並清空結果，原文維持不變。

## 找出重複鍵

按「找重複鍵」可以在合併或套用差異前檢查原文。也可從終端機或 MCP 使用同一功能。

```sh
printf '%s' '{"ui":{"size":1,"size":2}}' | agenticos --json-tools duplicates
agenticos --local-tool json_tools '{"mode":"duplicates","text":"{\"ui\":{\"size\":1,\"size\":2}}"}'
```

結果依原文順序排列。下例中，`/ui/size` 第一次出現在第 8 欄，第二次出現在第 17 欄。

```json
[
{"pointer":"/ui/size","first_line":1,"first_column":8,"line":1,"column":17}
]
```

行與欄從 1 起算，位置指向鍵名的開頭引號。換行以 LF 計算，欄位按 Unicode 碼位計算。鍵名先解碼再比對，因此 `"a"` 和 `"\u0061"` 在同一物件中會被列為重複。不同物件內的同名鍵互不影響。同一鍵出現三次時會列出兩筆，均指向第一次的位置。無重複鍵會回傳 `[]`。重複鍵的 JSON 指標可能對應多處，請依原文位置修正。

## 合併部分設定

按「比對 / 合併」，在第二欄選「合併」。將現有設定貼入「原文」，只把要變更的設定貼入「合併內容」，按「預覽結果」或 Ctrl / ⌘ + Enter。切換模式會保留草稿，修改輸入會清除舊結果。預覽不會寫回原始檔。

例如要關閉提示音、移除過期欄位並保留介面語言，可以直接呼叫本機工具。

```sh
agenticos --local-tool json_merge '{"text":"{\"ui\":{\"lang\":\"zh-TW\",\"sound\":true},\"old\":1}","patch":"{\"ui\":{\"sound\":false},\"old\":null}"}'
```

回傳的 `text` 為 `{"ui":{"lang":"zh-TW","sound":false}}`。MCP 的 `json_merge` 使用相同參數，`text` 和 `patch` 各為最多 32 KiB 的 JSON 字串。

```sh
agenticos --json-tools merge settings.json changes.json
printf '%s' '{"ui":{"sound":false},"old":null}' | agenticos --json-tools merge settings.json -
```

合併遵循 JSON Merge Patch 的規則。物件逐層合併，原值若非物件就從空物件開始。欄位值為 `null` 時刪除該欄。陣列與純量整體替換，根層的 `null` 也會替換整份文件。若需保留欄位並設成 `null`，可用「套用」的 JSON Patch 操作。結果依鍵名排序並保留數字原文。每份 GUI 或 CLI 輸入上限為 1 MiB，最多 128 層。重複鍵會中止合併。

### 讓 Agent 直接處理工具結果

當同一份結果中包含原始設定和變更內容，可在本機合併後只取出需要的欄位。下例輸出 `false`。

```sh
printf '%s' '{"base":{"ui":{"sound":true}},"changes":{"ui":{"sound":false}}}' | agenticos --transform '[{"op":"json_merge","pointer":"/base","patch":{"pointer":"/changes"}},{"op":"select","pointer":"/ui/sound"}]'
```

`json_patch` 用 `right` 指定目標文件。`json_apply` 和 `json_merge` 用 `patch` 指定操作清單或部分設定。省略主資料的 `pointer` 時使用整份輸入。第二份資料可傳 JSON 文字或用 `{"pointer":"/changes"}` 取自同一步的輸入。選到字串時會取出字串內文，所以字串內文也須是有效 JSON。

按需 MCP 的 `agenticos.call` 可在 `steps` 陣列中使用這些步驟。對話內的 `transform_tool_result` 還可用 `{"call_id":"前一次呼叫的編號","pointer":"/text"}` 引用同一對話中成功的工具結果。每一步輸入、輸出各限 256 KiB。

## 比對設定檔與產生 JSON Patch

按「比對 / 合併」，將修改前的 JSON 貼入「原文」，修改後的 JSON 貼入「目標」。按「產生差異」或 Ctrl / ⌘ + Enter，就能複製由原文轉到目標的操作清單。修改任一份輸入會立即清除舊結果。工具只產生清單，兩份原始檔案都保持不變。

```sh
agenticos --json-tools patch before.json after.json
agenticos --json-tools patch - after.json < before.json
agenticos --local-tool json_patch '{"before":"{\"ports\":[80,443]}","after":"{\"ports\":[8080]}"}'
```

MCP 使用 `json_patch`，傳入 `before` 和 `after` 兩個字串。回傳的 `count` 是操作數，`text` 是可另存為 JSON 的完整清單。上例先將第一項改為 8080，再移除第二項。

```json
[{"op":"replace","path":"/ports/0","value":8080},
{"op":"remove","path":"/ports/1"}]
```

比較時忽略物件鍵序、排版和等價的字串跳脫。數字按原文比對，`1` 與 `1.0` 會產生替換操作。陣列按索引對齊，連續移除時從尾端開始。操作順序有意義，請保留原順序。沒有變更時輸出 `[]`。遇到重複鍵會停止，避免路徑指向不明。

GUI 和 CLI 每份輸入最多 1 MiB，本機工具與 MCP 每份最多 32 KiB。上限為 128 層、4096 筆操作及 4 MiB 輸出。

## 套用與預覽 JSON Patch

在「比對」產生操作清單後，按「預覽差異」可檢查套用後的 JSON。若已有自己的操作清單，在第二欄選單切換到「套用」，貼入 JSON Patch，按「預覽結果」。比對、套用、合併各自保留第二欄草稿。有手動輸入的差異草稿時，介面會隱藏「預覽差異」，以免覆蓋草稿。

```sh
agenticos --json-tools apply before.json changes.json
agenticos --json-tools patch before.json after.json | agenticos --json-tools apply before.json -
agenticos --local-tool json_apply '{"text":"{\"ports\":[80]}","patch":"[{\"op\":\"add\",\"path\":\"/ports/-\",\"value\":443}]"}'
```

MCP 呼叫 `json_apply` 時，`text` 和 `patch` 都是 JSON 字串，各限 32 KiB。上例回傳的 `text` 為 `{"ports":[80,443]}`，`count` 為 1。GUI 和 CLI 原文上限為 1 MiB，差異檔上限為 4 MiB。結果會壓縮並依鍵名排序，保留數字原文。

支援 `add`、`replace`、`remove`、`move`、`copy`、`test`。陣列索引從 0 開始，`add` 可用 `-` 附加到尾端。空路徑可替換整份文件，無法移除整份文件。遇到錯誤就停止，整批成功才輸出結果，原始檔保持不變。

### 先核對版本再更新

`test` 在該步驟核對目前值。例如以下清單只在版本仍為 3 時更新為 4。欄位不存在或值不符時會回報失敗的操作序號，且不輸出部分結果。通過的檢查也計入 `count`。

```json
[{"op":"test","path":"/version","value":3},{"op":"replace","path":"/version","value":4}]
```

核對時物件鍵序不影響結果，陣列順序與值的型別必須相同。數字按十進位值比較，例如 `1.0` 和 `1e0` 相等。產生差異時仍會保留數字寫法的變更。

### 搬移與複製欄位

在「套用」貼上操作清單。`from` 指定來源，`path` 指定目的，兩者均使用 JSON Pointer。下例會把第一組連接埠移到尾端，再把更新後的清單複製到 `backup`。

```sh
printf '%s' '[{"op":"move","from":"/ports/0","path":"/ports/-"},{"op":"copy","from":"/ports","path":"/backup"}]' |
  agenticos --json-tools apply before.json -
```

若 `before.json` 為 `{"ports":[80,443]}`，會得到 `{"backup":[443,80],"ports":[443,80]}`。CLI、GUI 和 MCP 的 `json_apply` 都接受同一份操作清單。

- `move` 先移除來源，再依當時的陣列索引插入。目的不可在來源的子路徑內。來源與目的相同時，仍會檢查來源存在。
- `copy` 保留來源，後續編輯副本不影響原值。為避免反覆複製造成記憶體暴增，每批複製成本上限為 16 MiB。每個節點計 64 位元組，另加鍵名和純量原文的 UTF-8 位元組數。
- 目的為物件欄位時會新增或覆寫，目的為陣列位置時會插入。目的上層必須存在，空字串代表整份文件。

## 依鍵名排序

按「依鍵名排序」或執行 `agenticos --json-tools sort settings.json`，可以在比較兩份設定檔前，先將各層物件依鍵名排序並縮排。比較方式採解碼後的 UTF-16 碼元順序，區分大小寫。陣列順序、同名鍵的相對順序、跳脫寫法與數值原文都會保留。例如 `{"z":1,"a":2,"a":3}` 會先列出兩個 `a`，再列出 `z`。

Agent 可在 `cli:json_tools` 指定 `"mode":"sort"`，本機轉換步驟可使用 `{"op":"json","mode":"sort"}`。

## JSONL 日誌

按「JSONL」展開工具列。若日誌裡有兩個同名欄位，先用「JSONL · 找重複鍵」查出來源位置，再用「JSONL · 展開路徑」查看同一路徑的每個原始值。每一行獨立處理，同名欄位跨行出現不算重複。行號與欄號從 1 起算，空白行仍占一個行號，欄號按 Unicode 碼位計算，指向鍵名的起始雙引號。

```sh
printf '%s\n' '{"id":1}' '' '{"id":2,"id":3}' | agenticos --json-tools duplicates-jsonl
printf '%s\n' '{"id":1}' '' '{"id":2,"id":3}' | agenticos --json-tools flatten-jsonl
```

第一個指令會指出第 3 行的 `/id` 分別出現在第 2 與第 9 欄。第二個指令依原文順序輸出以下陣列。

```json
[
{"line":1,"pointer":"/id","value":1},
{"line":3,"pointer":"/id","value":2},
{"line":3,"pointer":"/id","value":3}
]
```

路徑相對於各行的根值，根值本身用空字串表示。空物件與空陣列會保留，數字維持原始寫法。任一行格式錯誤或整份報告超過 4 MiB 時，不會交付部分結果。只有空白行時回傳 `[]`。

本機 MCP 工具 `json_tools` 可傳入 `{"mode":"duplicates-jsonl","text":"{\"id\":1}\n\n{\"id\":2,\"id\":3}"}`。Agent 轉換流程可用 `{"op":"json","mode":"flatten-jsonl"}` 展開上一步取得的文字。

要快速核對日誌結構，按「JSONL」再按「JSONL 摘要」。結果只包含計數，`records` 為非空白記錄筆數，`values` 包含每筆的根值和所有子值，`keys` 包含重複鍵。`max_depth` 取各筆的最大容器深度，純量為 0。全空白日誌的各項計數都是 0。若任一筆格式錯誤，會指出原文行號並清除結果。

以下資料有兩筆記錄、四個值和兩個鍵，最大深度為 1。第一筆的兩個同名鍵都會計入。

```sh
printf '%s\n' '{"id":1,"id":2}' '' 'true' | agenticos --json-tools summary-jsonl
```

本機 MCP 的 `json_tools` 接受 `{"mode":"summary-jsonl","text":"{\"id\":1,\"id\":2}\n\ntrue"}`。在 Agent 轉換流程使用 `{"op":"json","mode":"summary-jsonl"}`，可直接統計上一步的日誌。

按「JSONL」後可逐行驗證，或使用 Ctrl + Enter、⌘ + Enter。每行須有一個完整的 JSON 值，空白行會略過。錯誤會標示原文行號，並清除舊結果。「轉為陣列」將每筆資料收進同一個陣列。「陣列轉 JSONL」將最外層陣列的每個元素各寫一行，保留內層陣列、重複鍵、跳脫序列與數值原文。空陣列輸出零筆，空白日誌轉為 `[]`。

```sh
agenticos --json-tools validate-jsonl events.jsonl
agenticos --json-tools from-jsonl events.jsonl
agenticos --json-tools to-jsonl events.json
```

Agent 使用 `cli:json_tools` 的 `mode` 指定上述操作。驗證成功回傳 `{"valid":true}`，摘要和互轉回傳 `text`。本機轉換流程也能使用 `{"op":"json","mode":"from-jsonl"}`。驗證時每行上限為 128 層，轉為陣列時須預留一層給外層陣列。

## 列出鍵名與索引

在 JSON Pointer 輸入路徑後按「列出鍵名」。留空會列出根節點的直接子項。物件依原文順序列出鍵名，保留重複鍵。陣列則列出從 0 開始的整數索引。空物件和空陣列都回傳 `[]`。指向單一數值、文字、布林值或 null 時會提示改選物件或陣列。路徑本身遇到重複鍵時無法唯一定位，需先修改原文。

```sh
printf '%s' '{"items":[{"name":"甲"},{"name":"乙"}]}' | agenticos --json-tools keys /items
agenticos --json-tools keys '' data.json
```

Agent 可用 `cli:json_keys`，參數與 `cli:json_pointer` 相同。傳入 `text` 和 `pointer`，結果的 `text` 是 JSON 陣列字串。例如上方第一個指令的結果為 `[0,1]`。

## 依路徑取值

在 JSON Pointer 欄位輸入 `/items/0/id`，按 Enter 或「取值」即可取出第一筆資料的 `id`。結果保留 JSON 的引號、跳脫字元與數字寫法。按「縮排」或「壓縮」仍會處理完整原文。

| 路徑 | 取出的內容 |
| --- | --- |
| 留空 | 整份 JSON |
| `/` | 名稱為空字串的欄位 |
| `/a~1b/~0` | 先取 `a/b`，再取 `~` |
| `/items/0` | `items` 陣列的第一個元素 |

索引從 0 開始，不接受前導零。路徑最多 256 個 UTF-8 位元組、32 層。遇到缺少欄位、索引超出範圍或指定鍵重複時會提示錯誤。值為 `null` 時會正常輸出 `null`。

## 批次取欄

### 取出一欄

在「批次取欄」選擇輸出方式。選「單欄陣列」可保留原始 JSON 型別與數字寫法，選「逐行清單」可將結果直接複製到「文字統計」。切回「欄位物件」會保留原有的欄名與分組設定。

例如輸入 `{"items":[{"file":"圖10"},{"file":"圖2"},{"file":"圖10"}]}`，將陣列路徑設為 `/items`，JSON Pointer 設為 `/file`，再按「取值」。若輸入本身就是陣列，陣列路徑留白。若每筆已是要取出的值，JSON Pointer 也可留白。

「產生步驟」會輸出 `pluck` 設定，可交給 CLI、MCP 的 `data_pipeline` 或 Agent 的 `transform_tool_result`。下例先取檔名，再去重與自然排序，得到「圖2」和「圖10」兩行。

```sh
printf '%s' '{"items":[{"file":"圖10"},{"file":"圖2"},{"file":"圖10"}]}' |
  agenticos --transform '[{"op":"pluck","rows_pointer":"/items","pointer":"/file","lines":true},{"op":"text_lines","mode":"unique"},{"op":"text_lines","mode":"asc"}]'
```

`lines` 預設關閉。開啟後每筆以 LF 結尾，空字串保留一行，空陣列沒有輸出。數字、布林值和 `null` 使用原始文字，字串解除 JSON 跳脫。物件、陣列和含 CR 或 LF 的字串無法直接轉為單行，請改用「單欄陣列」。兩種模式都會在指定欄位不存在或鍵名有歧義時停止。

### 依欄位去重並保留整筆紀錄

在「批次取欄」選擇「去重留首筆」或「去重留末筆」，設定一到十六個欄位。例如將欄名填為 `device`，路徑填 `/device`，便能從多次取樣中保留每台設備的首筆或末筆資料。欄名用來識別條件，須互不重複。輸出會保留整筆原始紀錄，包含沒有指定的欄位。

```sh
printf '%s' '[{"device":"A","load":10},{"device":"B","load":20},{"device":"A","load":30}]' |
  agenticos --transform '[{"op":"dedup","fields":[{"name":"device","pointer":"/device"}],"keep":"last"}]'
```

結果是 `[{"device":"B","load":20},{"device":"A","load":30}]`。位置依保留紀錄在輸入中的順序決定，不會自動依時間戳排序。省略 `keep` 時預設保留首筆。

「產生步驟」可交給 MCP 的 `data_pipeline` 或 Agent 的 `transform_tool_result`。使用 `from: "jsonl"` 及 `rows_pointer` 時，各行的陣列一起去重。每個鍵必須是純量，數字保留原始寫法，字串先解碼再比對。缺少欄位或鍵不明確會中止整次操作。所有不同鍵的編碼合計上限為 256 KiB。

### 分組保留明細

在「批次取欄」的輸出選單選「分組保留明細」，將欄名填為 `city`，路徑填 `/city`。按「分組保留明細」可同時看到各組筆數和原始紀錄。只需要統計時，改選「欄位物件」並勾選「分組計數」。

```sh
printf '%s' '[{"city":"台北","id":1},{"city":"台南","id":2},{"city":"台北","id":3}]' |
  agenticos --transform '[{"op":"group_count","fields":[{"name":"city","pointer":"/city"}],"include_rows":true}]'
```

第一組的 `count` 是 2，`rows` 依序包含編號 1、3 的完整紀錄。分組順序依第一次出現的位置決定。組內保留原始欄位、數字寫法和重複鍵。分組鍵本身仍須能唯一定位至純量。

按「產生步驟」可將同一組設定交給 MCP 的 `data_pipeline`、延遲調用的 `agenticos.call` 或 Agent 的 `transform_tool_result`。支援 JSONL 和巢狀陣列。啟用明細時，輸出欄名不能使用 `count` 或 `rows`。每步輸入及輸出各限 256 KiB，超過時會回報錯誤，不會截斷紀錄。

### 分組計數

勾選「分組計數」可依一到十六個欄位統計筆數。以訂單資料為例，將輸出欄名設為 `city`、路徑填 `/address/city`，再加一欄 `status`、路徑填 `/status`。按「分組計數」後，每個城市與狀態的組合只出現一次，`count` 表示該組筆數。按「產生步驟」可把同一份設定交給 CLI 或 Agent。

```sh
printf '%s' '[{"address":{"city":"台北"},"status":"已寄出"},{"address":{"city":"台北"},"status":"已寄出"}]' |
  agenticos --transform '[{"op":"group_count","fields":[{"name":"city","pointer":"/address/city"},{"name":"status","pointer":"/status"}]}]'
```

結果為 `[{"city":"台北","status":"已寄出","count":2}]`。各組依首次出現的順序排列。JSONL 可跨行統計，巢狀陣列使用下方的「陣列路徑」設定。

分組欄位可填字串、數字、布林值或 `null`。字串解碼後比較，數字依原始寫法區分，因此 `1`、`1.0` 與 `"1"` 是三組。欄位不存在、路徑對應到重複鍵或值為物件與陣列時，整次統計會停止。輸出欄名 `count` 保留給筆數。

### 一般取欄

按「批次取欄」，選擇 JSON 陣列或 JSONL。每列左側填入輸出欄名，右側填入相對於每筆資料的 JSON Pointer，路徑留空會取出整筆。按「新增欄位」可擷取最多 16 欄。按「擷取」或在原文區按 Ctrl + Enter 或 ⌘ + Enter，結果區會顯示可複製的 JSON 物件陣列。畫面自動折行，複製時不會額外插入換行。

例如原文為 `[{"job":{"id":9007199254740993},"status":"完成"}]`，設定「編號」對應 `/job/id`、「狀態」對應 `/status`，即可取得 `[{"編號":9007199254740993,"狀態":"完成"}]`。JSONL 每行一筆，略過空白行，錯誤行號仍依原文計算。缺欄或路徑中的鍵重複時，請依狀態列提示的列與欄修正。

資料放在巢狀陣列時，可在「陣列路徑」填入 `/data/items`，或在 `project` 步驟中指定 `rows_pointer`。欄位路徑仍以每個陣列元素為起點。JSONL 會依輸入順序合併各行的指定陣列，空陣列不產生資料列。路徑留空時，JSON 使用最外層陣列，JSONL 則把每個非空行當作一筆。指定的陣列不存在、路徑有重複鍵或值不是陣列時，整批停止，不回傳部分結果。

```sh
printf '%s' '{"data":{"items":[{"id":42},{"id":43}]}}' |
  agenticos --transform '[{"op":"project","rows_pointer":"/data/items","fields":[{"name":"編號","pointer":"/id"}]}]'
```

「產生步驟」只輸出格式、路徑與欄位設定，可直接用於 `agenticos --transform`，或作為 `desktop:transform_tool_result` 的 `steps` 字串。若資料在命令回傳的 `stdout` 內，請在步驟陣列開頭加上 `{"op":"select","pointer":"/stdout"}`。批次輸入與輸出各限 256 KiB，步驟設定最多 4096 位元組。

```sh
agenticos --transform '[{"op":"project","from":"array","fields":[{"name":"編號","pointer":"/job/id"},{"name":"狀態","pointer":"/status"}]}]' jobs.json
```

## 命令列

從檔案或標準輸入讀取一份 UTF-8 JSON。成功時驗證指令印出 true，其他模式印出結果。失敗時以非零狀態結束，錯誤訊息送至標準錯誤。

```sh
agenticos --json-tools validate data.json
agenticos --json-tools pretty data.json > formatted.json
agenticos --json-tools compact < formatted.json
printf '%s' '{"items":[{"id":9007199254740993}]}' | agenticos --json-tools select /items/0/id
agenticos --json-tools select '/a~1b/~0' data.json
```

## Agent 呼叫

取值請使用 `cli:json_pointer`。以下參數會回傳 `{"text":"9007199254740993"}`，可將 `text` 當成 JSON 原文交給後續工具。

```json
{"text":"{\"items\":[{\"id\":9007199254740993}]}","pointer":"/items/0/id"}
```

使用 `agenticos --find-tools '驗證 JSON' --json` 查詢 `cli:json_tools`。傳入 JSON 原文及操作模式，例如以下參數。

```json
{"mode":"compact","text":"[ 1.00, 9007199254740993 ]"}
```

成功時回傳 `valid`，縮排、壓縮與排序另回傳 `text`。縮排和壓縮時只調整字串外的空白，保留重複鍵、欄位順序、跳脫序列及數字的原始寫法。驗證只檢查 JSON 語法，並不檢查特定資料結構或欄位是否重複。

單份文件驗證、取值與排版的桌面和命令列輸入上限為 1 MiB，Agent 文字參數上限為 32 KiB。容器最多巢狀 128 層，排版結果最多 4 MiB。

## 結構摘要

在桌面選「結構摘要」，或執行以下指令。摘要不列出欄位名稱或原始值。

```sh
printf '%s' '{"a":[],"a":false}' | agenticos --json-tools summary
agenticos --local-tool json_tools '{"mode":"summary","text":"[1,true]"}'
printf '%s' '[1,true]' | agenticos --transform '[{"op":"json","mode":"summary"}]'
```

MCP 使用同一個 `json_tools` 工具和參數。`values` 包含根值，等於 `objects`、`arrays`、`strings`、`numbers`、`booleans`、`nulls` 的總和。鍵名只計入 `keys`，同名欄位逐次計算。`max_depth` 計算最深的容器層數。第一個範例有 2 個鍵、3 個值，最深為 2 層。

## 每組總筆數與不重複人數

在批次處理中選「分組計數」或「分組保留明細」，再勾選「統計不重複值」。例如以 `/team` 分組，統計路徑填 `/user/id`，同一人重複出現時，每筆都計入 `count`，但該人在同組的 `distinct_count` 只計一次。

```sh
printf '%s' '[{"team":"A","user":{"id":1}},{"team":"A","user":{"id":1}},{"team":"A","user":{"id":2}}]' |
  agenticos --transform '[{"op":"group_count","fields":[{"name":"team","pointer":"/team"}],"distinct_pointer":"/user/id"}]'
```

結果為 `[{"team":"A","count":3,"distinct_count":2}]`。Agent 的 `transform_tool_result` 和 MCP 的 `data_pipeline` 可沿用同一組步驟。

路徑相對於每筆資料，留空代表整筆純量。缺欄、物件或陣列會報錯。`null` 算一種值，與字串 `"null"` 分開計算。數字沿用原始寫法，`1`、`1.0` 和 `"1"` 分別計數。啟用時不可將分組欄命名為 `distinct_count`。
