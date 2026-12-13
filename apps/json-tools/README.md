# JSON 工具

在「應用程式庫」的「開發工具」開啟 JSON 工具。將一份 JSON 貼到原文區，按「驗證」檢查語法，按「縮排」或「壓縮」產生可複製的結果。Ctrl + Enter 或 ⌘ + Enter 可快速縮排。原文保留在目前視窗，關閉前請自行儲存需要的內容。

## 依鍵名排序

按「依鍵名排序」或執行 `agenticos --json-tools sort settings.json`，可以在比較兩份設定檔前，先將各層物件依鍵名排序並縮排。比較方式採解碼後的 UTF-16 碼元順序，區分大小寫。陣列順序、同名鍵的相對順序、跳脫寫法與數值原文都會保留。例如 `{"z":1,"a":2,"a":3}` 會先列出兩個 `a`，再列出 `z`。

Agent 可在 `cli:json_tools` 指定 `"mode":"sort"`，本機轉換步驟可使用 `{"op":"json","mode":"sort"}`。

## JSONL 日誌

按「JSONL」後可逐行驗證，或使用 Ctrl + Enter、⌘ + Enter。每行須有一個完整的 JSON 值，空白行會略過。錯誤會標示原文行號，並清除舊結果。「轉為陣列」將每筆資料收進同一個陣列。「陣列轉 JSONL」將最外層陣列的每個元素各寫一行，保留內層陣列、重複鍵、跳脫序列與數值原文。空陣列輸出零筆，空白日誌轉為 `[]`。

```sh
agenticos --json-tools validate-jsonl events.jsonl
agenticos --json-tools from-jsonl events.jsonl
agenticos --json-tools to-jsonl events.json
```

Agent 使用 `cli:json_tools` 的 `mode` 指定上述操作。驗證成功回傳 `{"valid":true}`，互轉另回傳 `text`。本機轉換流程也能使用 `{"op":"json","mode":"from-jsonl"}`。驗證時每行上限為 128 層，轉為陣列時須預留一層給外層陣列。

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
