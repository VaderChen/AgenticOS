# 多表彙整

在「辦公」類別開啟「多表彙整」（`office.table-stack`），可將每月或各店報表依欄名對齊，按來源順序逐列追加。需要用編號查找另一份表格的欄位時，可使用[表格工具](../table-tools/README.md)的跨表查找。

## 從桌面合併檔案

1. 按「開啟檔案…」選取一份表格，或按「貼上表格」從試算表貼入含標題的文字。確認名稱和格式，再按「套用」。第一次新增會取代示範資料。重複操作加入其他來源。
2. 選取左側來源，用上下箭頭改變順序。「編輯」可修正內容或同名欄位。「移除」只會移除工作區的項目。此工作區不會自動存檔。
3. 按「檢查缺欄」查看各來源的欄名。「—」代表該來源沒有這一欄。原表有欄名但未填值時，預覽保留空白。
4. 選擇對齊方式、來源欄及是否去重。按「複製全部 TSV」可貼入試算表。「另存全部…」可選 CSV 或 TSV，透過系統另存新檔。兩者都包含所有頁，標題只出現一次。
5. 本機 Mac App 的「辦公與表格」工具也有多表彙整表單。每個來源可分別設定名稱、格式和表格內容。

| 對齊方式 | 行為 |
| --- | --- |
| `union` | 預設保留全部欄位，依欄名第一次出現的順序排列。原表缺欄時補空字串 |
| `common` | 只保留每份表都有的欄，沿用首表欄序。沒有共同欄名時停止並提示 |
| `strict` | 允許欄位順序不同，任一欄缺漏就停止，不輸出部分表格 |

預設保留重複列。去重會比較對齊後的資料欄，忽略額外加入的來源名稱，保留最先出現的一筆。缺欄補出的空字串和實際空白字串相等。只留共用欄時，兩列若只在排除欄不同，也會視為重複。比對區分大小寫、空白和前導零。

網頁版預設開啟「公式轉文字」。在複製或另存時，若第一個非空白字元是 `=`、`+`、`-`、`@` 或對應全形符號，會在原文開頭加上單引號，包括有正負號的數字。輸入、畫面和去重使用原文。CLI 和 MCP 預設輸出原文。若需讓試算表保留前導零，請將編號欄以文字格式匯入。

## 終端機

把不同檔案合併成一份 UTF-8 CSV。請選用新的輸出檔名。下例的 `-C` 會讓 shell 拒絕覆寫現有的一般檔案。

```sh
(set -C
 agenticos --table-stack --files --source-column 來源 --dedup --protect 一月.csv 二月.tsv 三月.jsonl > 彙整.csv)
```

檔案模式預設輸出 CSV，指定 `--to tsv` 可改用 TSV，`--mode common` 可只保留共用欄。依副檔名讀取 CSV、TSV、JSON、JSONL 或 NDJSON，JSON 可為二維字串陣列或物件陣列。來源名稱取檔名，須互不重複。工具先驗證全部表格，才將所有資料寫到標準輸出。使用 `>` 時，shell 會在執行前先建立檔案，請一併檢查結束狀態。

以下範例將兩份文字資料送入共用分析介面。輸出為 JSON，保留來源「北店」的 `01` 與「南店」的 `02`。

```sh
agenticos --table-stack - <<'JSON'
{"tables":[{"name":"北店","text":"料號,數量\n01,2"},{"name":"南店","format":"tsv","text":"數量\t料號\n3\t02"}],"source_column":"來源","to":"csv"}
JSON
```

## 本機 Agent

可用 `agenticos --find-tools app:office.table-stack --json` 查詢工具，或以 `agenticos --mcp --allow table_stack` 供應本機唯讀服務。`table_stack` 的 `request` 為 JSON 字串。一般 MCP、按需工具、桌面 Agent、工作範本 `stack-tables` 和 `agenticos/calculateFlow` 共用同一份請求。工具只接收文字，不接受路徑。

```sh
agenticos --local-tool table_stack - <<'JSON'
{"request":"{\"tables\":[{\"name\":\"A\",\"text\":\"id,qty\\n01,2\"},{\"name\":\"B\",\"text\":\"qty,id\\n3,02\"}],\"source_column\":\"來源\",\"to\":\"csv\"}"}
JSON
```

- `tables` 包含 2 至 16 份來源。每份指定唯一的 `name`、`text` 和選填的 `format`。格式可用 `csv`、`tsv`、`json`（二維字串陣列）、`records`（物件陣列）、`jsonl`，預設 CSV。
- `mode` 選擇欄位規則。`source_column` 指定額外的首欄名稱，不得與任一原始欄名重複。`dedup` 為布林值。
- `summary` 為全部來源數、原始與輸出筆數、重複列、補空格數和輸出欄數。`sources` 逐表列出原始與保留筆數、重複列及欄數。`missing` 是 `columns` 中缺少的欄位索引，`excluded_missing` 則對應被排除的 `excluded`，索引從零開始。
- `offset` 從零開始，`limit` 可設定 1 至 100，預設 20。`items` 依 `columns` 順序輸出本頁二維字串。指定 `to` 為 `csv` 或 `tsv` 會另回傳本頁含標題的 `text`，可用 `protect:true` 啟用公式轉文字。
- `page_size` 表示本頁容量，若接近回應上限，會縮小並提早分頁。請用 `next_offset` 續查直到 `null`，各頁摘要不重複加總。工作流程可使用 `/summary/kept`，單頁結果可將 `/text` 傳給 `table_query`。

每份表格至多 256 KiB、含標題 32,768 格。合計至多 64 種資料欄名，來源與欄名均須非空且在 128 UTF-8 位元組內。桌面網頁、CLI 的 JSON 模式與 MCP 請求最多 64 KiB，範本參數最多 32 KiB。網頁剪貼簿上限 16 KiB，另存上限 256 KiB。大檔請使用 `--files`。
