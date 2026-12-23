# 表格資料品質

在「表格資料品質」貼上資料，選擇格式與第一列用途，按「檢查資料」。留空規則時只做統計。欄號由 1 起算，支援用逗號指定多欄。日期、整數、十進位數和布林值可同時檢查。每欄只能指定一種格式，並可同時設為必填、不可重複。

按「載入範例」可查看重複訂單、無效日期與缺少品項。每欄的色條表示非空白比例。依問題列號回到資料檢查，列號排除標題，含換行的引號欄位仍算同一筆。摘要每欄最多列出前五個問題列號，完整問題筆數見「違規」。有問題時按「查看問題明細」，即可翻頁查詢所有違規格，兩種檢視會分別記住頁次。更改資料或規則會清除前次結果。重複欄名用欄號區別。

## 本機調用

下列命令可在標準輸入提供一份 JSON。請求最多 64 KiB，表格含欄名最多 32,768 格。

```sh
agenticos --table-profile - <<'JSON'
{"data":"編號,日期,數量\n001,2024-02-29,2\n001,2026-02-29,3","rules":[{"column":1,"required":true,"unique":true},{"column":2,"kind":"date"},{"column":3,"kind":"integer"}]}
JSON
```

同一筆資料的編號重複且日期無效，結果為 `valid=false`、`summary.invalid_rows=1`。第一、二欄的 `first_rows` 均為 `[2]`。

- 本機 MCP 工具 `table_profile`、CLI `agenticos --local-tool table_profile` 和 Agent 工作範本 `table-quality` 都接收 `request` 字串，內容為上面的 JSON。可用 `agenticos --find-tools app:office.table-profile` 查詢。
- 在 Agent 工具測試台，可檢查 `/valid` 是否為 true。未指定規則時回傳 null。分頁以 `next_offset` 續查，摘要每頁預設 12 欄，明細每頁預設 12 格，可設定 `limit` 為 1 到 50。每頁的 `summary` 與 `valid` 都涵蓋全表。
- `format` 支援 csv、tsv、json 二維字串陣列、records 物件陣列與 jsonl。前三種格式若無欄名，請設定 `header:false`，否則第一筆會當成欄名出現在報表中。物件格式固定使用屬性名稱。欄名最多 128 位元組，不能含控制字元。
- 每欄可同時使用 `required`、`unique` 和 `kind`，同一欄的條件須合併為一條規則。空白只受必填限制。去除首尾空格、定位及換行後檢查格式，支援 integer、decimal、date（YYYY-MM-DD）與 boolean（true 或 false，不分大小寫）。數字不接受科學記號。
- 相異與重複只計非空值，按原文區分 001 與 1。第二次出現起才列為重複。回傳含欄名、統計與問題列號，請避免在欄名中放入個資。工具不讀取路徑、不執行公式，也不更改輸入資料。

## 查詢問題明細

在 CLI、MCP 或 `table-quality` 範本的請求中加上 `"view":"issues"`。省略或指定 `"view":"columns"` 都會取得原有欄位摘要。

```sh
agenticos --table-profile - <<'JSON'
{"view":"issues","data":"數量,已出貨\nA,true\nA,否","rules":[{"column":1,"unique":true,"kind":"integer"},{"column":2,"kind":"boolean"}]}
JSON
```

這份資料有 2 列、3 格需要修正。第二筆數量和第一筆重複，且不符合整數格式。兩項原因合併在同一筆明細，`duplicate_of` 為 1，`expected_kind` 為 `integer`。

- `issue_count` 是全表違規格數，`summary.invalid_rows` 是全表問題列數。分頁時兩者都不需要加總。
- `items` 依欄號 `column`、資料列號 `row` 排序。空白必填格的 `required_missing` 為 true。沒有違反唯一規則時 `duplicate_of` 為 null，沒有格式錯誤時 `expected_kind` 為 null。
- 沿用原資料和規則，將 `next_offset` 填入下一次請求的 `offset`，直到 `next_offset` 為 null。桌面複製的 JSON 和表格只包含目前頁面。明細含欄名，不含儲存格原文。

## 只傳問題列號或統計

桌面上的「報表內容」可選「問題列範圍」或「僅統計」。收到資料後，先以統計確認能否匯入。需要重查的資料集中在幾段時，可只匯出問題列範圍。兩者都會完整檢查整張表，結果不含欄名和原始儲存格。計算請求仍包含原始資料，分享時請選擇複製結果。

| `view` | 回傳內容 |
| --- | --- |
| `columns`（預設） | 每欄缺值、重複、格式檢查與前五個問題列號 |
| `issues` | 逐格問題明細，含欄名 |
| `ranges` | `items` 按起始列排序，合併相鄰問題列，含 `first_row`、`last_row`、`rows`。以區間翻頁，`range_count` 統計全部區間 |
| `summary` | 只回傳 `view`、`summary`、`valid` 與 `issue_count`。不分頁，請省略 `offset` 或設為 0 |

例如下列資料的第 2、3、5 列格式不符。前兩列相鄰，合併為一段。分頁單位是區間，所以第一頁有兩列，傳回的下一頁起點是 1。列號不含標題，含引號換行的資料仍算一列。

```sh
agenticos --table-profile - <<'JSON'
{"data":"數量\n1\na\nb\n4\nc","rules":[{"column":1,"kind":"integer"}],"view":"ranges","limit":1}
JSON
```

本機 MCP 使用 `table_profile` 的 `request` 字串傳同一份 JSON。Agent 可用 `/valid` 判斷檢查是否通過，未指定規則時為 null。多個欄位同時違規時，`/summary/invalid_rows` 對該列只計一次，`/issue_count` 仍會逐格計算。

## 在本機重用規則檔

Mac 表單的「複製規則」可另存為 UTF-8 JSON，也可以直接建立檔案。例如將以下內容存為 `規則.json`。

```json
{"format":"csv","header":true,"view":"summary","rules":[{"column":1,"required":true,"unique":true},{"column":2,"kind":"integer"}]}
```

```sh
agenticos --table-profile --policy 規則.json < 訂單.csv
```

這個 CLI 用法會分開讀取規則與表格。規則檔最多 64 KiB，必須省略 `data`。標準輸入直接接受最多 256 KiB、連標題最多 32,768 格的原始資料。一般 JSON 請求與 MCP 仍有 64 KiB 上限，不能藉由工具指定檔案路徑。工具不會改寫來源。
