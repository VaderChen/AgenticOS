# 在指定應用程式內尋找工具

在工具目錄、`agenticos --find-tools`、本機 Agent 的 `find_tools` 和 `list_tools`，以及延遲載入的 MCP 入口 `agenticos.search`，都能用相同查詢篩選工具。工具是否可用仍取決於目前的系統、桌面狀態與連線權限。

在桌面工具目錄輸入名稱的開頭，例如 `text_st` 或 `cli.text_st`，用 ↑、↓ 選取結果。選取列出現 `Tab` 時，按 Tab 或點選該按鈕即可填入完整工具名稱並繼續編輯。點選名稱則開啟工具說明。補全不會執行工具或改寫進階篩選條件。

輸入法停在全形模式時，工具搜尋也接受全形英數、空格與查詢符號。例如 `ｂｒｉｅｆ：ｆｉｒｓｔ：ｃｌｉ．ｊｓｏｎ＿ｋｅｙｓ｜計算機` 和 `brief:first:cli.json_keys|計算機` 會依序查找 JSON 鍵名和計算機工具。分頁保留原查詢。實際呼叫請使用結果中的工具名稱，參數內容與權限清單會保留原值。

| 想做的事 | 查詢 |
|---|---|
| 查看 JSON 工具的所有操作 | `app:development.json` |
| 找出支援排序選項的操作 | `app:JSON 工具 param:mode=sort` |
| 依用途找工具 | `app:development.json JSON Pointer` |
| 確認特定介面屬於此應用程式 | `app:JSON Tools cli.json_keys` |
| 同時限制命名空間與整組參數 | `cli:app:development.json args:text,mode=sort` |
| 找出簡報放映操作 | `app:Agentic Office 簡報 param:action` |

命名空間放在最前面，應用程式名稱與參數條件可互換順序，最後再加上用途或完整工具 ID。可使用繁中、英文、日文或韓文的完整顯示名稱，名稱含空白時會先比對最長的完整名稱。若有同名套件，請改用套件 ID。

```sh
agenticos --find-tools 'app:JSON 工具 param:mode=sort' --json
agenticos --local-tool desktop.list_tools '{"query":"app:development.json param:text","offset":"0"}'
```

同一次查詢只能指定一個應用程式及一組 `args:`。多個 `param:` 條件必須同時成立。使用 `next_offset` 翻頁時保留原查詢。若查無工具，可先移除用途或參數條件，再檢查套件 ID。Agent 顯示的候選名稱只供查詢，不會因為出現在提示中就開放呼叫。

## 辨識 Office 文件操作

查詢時可加上文件類型與儲存方式。預覽優先列出讀取工具，另存副本優先列出新檔工具，明確要求寫回原檔時優先列出更新工具。這只影響搜尋排序，沒有執行文件操作，也不會更改工具權限。

| 查詢 | 優先工具 |
| --- | --- |
| 預覽試算表向下填滿公式 | `spreadsheet_read` |
| Excel 文字轉數值並另存副本 | `spreadsheet_save` |
| 將試算表文字轉為數字並寫回 | `spreadsheet_update` |
| 預覽 Word 全部取代 | `office_read` |
| 簡報更換標題並另存副本 | `office_save` |
| 將 Word 段落排序寫回原檔 | `office_update` |

## 依工具能力搜尋

在桌面工具目錄清空搜尋欄後，點右側的交叉箭頭即可填入 `is:transformable`，再輸入應用程式或參數條件縮小範圍。點 × 清除查詢。

```sh
agenticos --find-tools 'is:transformable app:JSON 工具 param:mode=sort' --json
agenticos --find-tools 'desktop:is:core' --json
```

- `is:transformable` 列出支援結果轉換的 CLI 工具。在延遲載入的 MCP 連線中，可先用 `agenticos.search` 搜尋，再將選中的工具名稱、參數和 `steps` 一起交給 `agenticos.call`。
- `is:core` 列出目前可用的 Agent 核心工具。核心工具也可能改寫檔案，執行前請核對用途和參數。

每次查詢只能使用一個 `is:` 條件。搜尋先套用篩選和連線權限，再分頁。重複或不支援的類別會得到空結果。

## 依工具名稱或多語描述搜尋

若想改試其他工具，使用 `exclude:` 排除已嘗試的短名稱。它與 `name:` 共用下列格式，兩者各可使用一次，排除條件優先。排除只影響這次搜尋與候選提示，不會更動呼叫權限。先篩選再排名與分頁，`task_offsets` 也會依剩餘候選重新計算。

```sh
agenticos --find-tools 'app:development.json exclude:json_tools,json_pointer' --limit 3
agenticos --find-tools 'exclude:json_tools multi:app:development.json | app:development.table exclude:table_join' --json
```

第一行從 JSON 工具中略過兩個已試過的操作。第二行對所有分項排除 `json_tools`，另對表格分項排除 `table_join`。

用 `name:json_*` 找出短名稱以 `json_` 開頭的工具。可省略星號做完整比對，也能用一個星號表示零個以上的字元，如 `name:*_total`、`name:json_*keys`。命名空間另放在最前面，例如 `cli:name:json_* app:JSON 工具 param:mode=sort`。一次可在同一個 `name:` 後列出最多 16 個條件，以逗號分隔，中間不加空白。每項最多一個星號，不能只填星號。若有空項或格式錯誤，整次查詢回傳空清單。

例如 Agent 要讀取 JSON 鍵名和查詢指定欄位，可一次取得兩個工具的參數。

```sh
agenticos --find-tools 'cli:name:json_keys,json_pointer' --json
```

符合任一名稱且通過其他篩選的工具，依原目錄順序列出。重疊的名稱只會列出一次，連線未允許的工具不佔分頁名額。

關鍵字也會比對工具描述中的連續中日韓文字，優先採用明確的名稱和用途。新加入的工具可透過描述被搜尋，不需先登錄每一個別名。

## 一次搜尋多個需求

在 Agent 對話、CLI 或 MCP 搜尋工具時，可直接貼上兩到六行清單。每個非空白行都要有項目符號或編號，例如 `- `、`• `、`1. `、`一、`、`（１）`。一般段落、含有 `|` 的表格和小數不會自動拆成多項。搜尋工具只列出候選，並不執行清單中的動作。

```sh
agenticos --find-tools '- [x] 計算機
- [ ] 文字統計
- [ ] 最長連休
- [ ] cli.text_stats' --json --limit 2
```

上述查詢的 `task_offsets` 為 `[null, 0, 1, 0]`。已勾選的 `[x]` 或 `[X]` 會略過搜尋並保留位置。兩個文字統計項目指向同一個工具。MCP 的 `desktop.find_tools`、`desktop.list_tools` 和按需模式的 `agenticos.search` 可以把同樣的多行字串放進 `query`。每項仍受該連線的工具權限限制。

多行清單也可以先指定命名空間、套件及篩選條件。使用 `first:` 只取每個項目的首選，使用 `multi:` 或省略模式則交錯列出候選。例如只搜尋 JSON 工具的操作。

```sh
agenticos --find-tools 'cli:app:development.json first:
- [x] cli.json_pointer
- [ ] list keys
- cli.table_join
- cli.json_tools
- cli.json_keys' --json
```

這份清單的 `task_offsets` 是 `[null, 0, null, 1, 0]`。第一項已完成，第三項屬於其他套件。第二項與第五項都指向 `json_keys`。翻頁時每個位置都以完整結果為準。

單行輸入可用 `multi:` 加上最多六個分項，以 `|` 分隔。每個分項可指定自己的應用程式、參數或工具名稱。放在 `multi:` 前面的篩選條件對整批生效。

```sh
agenticos --find-tools 'multi:cli.json_tools | param:mode=sort cli.json_tools | cli.calculate' --json
```

這個例子的第一、二項都找到 `json_tools`，第三項找到 `calculate`。清單只列出兩個工具，`task_offsets` 為 `[0, 0, 1]`。每個數字是該分項的第一個候選在整份結果中從 0 起算的位置。重複分項仍保留對應位置。沒有符合且可用的工具時，該項是 `null`。

在桌面工具目錄貼上同一段 `multi:` 查詢，工具名稱前的編號對應從 1 開始的分項順序。上例中 `json_tools` 前會顯示 `1,2`，`calculate` 前會顯示 `3`。若有分項找不到工具，清單上方會列出其編號。

CLI、內建 Agent 的 `find_tools` 和 `list_tools`、一般 MCP 的 `desktop.find_tools` 和 `desktop.list_tools`，以及按需 MCP 的 `agenticos.search` 共用此欄位。只有有效的多項搜尋會附上 `task_offsets`。分頁時保留原查詢，將位置減去本頁的 `offset` 即得頁內索引。若候選不在本頁，可用該位置作為 `offset` 重新查詢。搜尋只提供候選，執行前仍應檢查工具用途和參數。

## 依檔案搜尋目的挑選工具

可用自然語言或[檔案搜尋條件](file-search.md)查詢。只查工具目錄時不會開啟或搜尋磁碟上的檔案。

| 查詢 | 優先工具 | 呼叫方式 |
|---|---|---|
| `依擁有者搜尋檔案` 或 `owner:other` | `host_filtered_search` | 在 `query` 指定 `owner:other`，可合用 `group:primary` |
| `grep owner:me` | `host_filtered_text_search` | 將 `owner:me` 放在 `filter`，以 `query` 指定要找的文字 |
| `加選 ext:csv`、`取消勾選 ext:txt` 或 `只保留勾選的檔案 kind:file` | `desktop_file_refine_selection` | `mode` 分別為 `add`、`remove`、`keep`，條件放在 `query`。只調整目前資料夾的勾選 |
| `搜尋硬連結` 或 `storage:linked` | `host_filtered_search` | 將條件放在 `query` |
| `在硬連結中搜尋文字` | `host_filtered_text_search` | 將 `storage:linked` 放在 `filter`，要找的文字放在 `query` |
| `grep perm:readonly` | `host_filtered_text_search` | 將 `perm:readonly` 放在 `filter`，要找的文字放在 `query` |

兩種搜尋工具都要指定絕對目錄 `path`。調整勾選會使用檔案管理員的目前資料夾，無須指定路徑。可用下列命令同時查詢兩種搜尋工具。

```sh
agenticos --find-tools 'multi:storage:linked | 在硬連結中搜尋文字' --limit 2 --json
```

## 先列名稱，再讀取參數

終端機可用下列指令列出可用工具、查詢單一工具的 MCP 定義，或先檢查參數。三個步驟都不會執行目標工具。

```sh
agenticos --local-tool --list --names
agenticos --local-tool --describe image_size_calc
agenticos --local-tool --check image_size_calc '{"source":"4032x3024","target":"1920x1080","anchor":"center"}'
```

`--names` 放在 `--list` 後面，每行輸出一個名稱，方便接到 `grep` 或 `head`。省略時維持原有 JSON 格式。`--describe` 使用清單中的名稱，例如 `text_stats`、`desktop.local_time`。兩者都接受 `--allow` 與 `--deny`，排除優先。

MCP 用戶端可用 `resources/templates/list` 找到 `agenticos://mcp/tools/{name}`，再以 `resources/read` 讀取單一工具的定義。例如查詢圖片尺寸計算器時，送出以下請求。

```json
{"jsonrpc":"2.0","id":3,"method":"resources/read","params":{"uri":"agenticos://mcp/tools/image_size_calc"}}
```

將回覆的 `result.contents[0].text` 解析成 JSON，即可取得和 `tools/list` 相同的名稱、說明及輸入結構。按需模式只列出 `agenticos.search` 和 `agenticos.call`，也可按名稱讀取搜尋結果中允許的工具定義。服務會重新確認工具是否可用，未授權、已離線或不存在的工具一律回傳 `-32002`。

## 只查工具識別碼

對已快取規格的工具，可先用 `ids:` 比對目前可用的完整 ID。這項查詢沿用連線權限、排序和分頁，省略說明、參數與調用別名。查詢本機 Agent 時不會載入或執行工具。

```sh
agenticos --find-tools 'ids:first:cli.json_tools|cli.text_stats' --json
```

CLI、Agent 與標準 MCP 的 `desktop.find_tools` 在 `matches` 提供字串陣列。上例為 `["cli.json_tools","cli.text_stats"]`。若使用 `first:` 或 `multi:`，仍可用 `task_offsets` 對應每個用途。桌面 `desktop.list_tools` 以 `tools` 回傳識別碼。

按需 MCP 的 `agenticos.search` 可用以下參數查詢，每頁最多 128 筆，仍受 `--page-size` 限制。結果的 `tools` 只包含完整 ID，沒有 `transformable` 清單。依 `next_offset` 續查。

```json
{"query":"ids:cli:name:json_*","limit":32}
```

選定後再向同一入口查詢輸入規格，將回傳的 `name` 用於 `agenticos.call`。需要工具說明時將 `query` 留空。

```json
{"query":"schema:","names":["cli.json_tools","cli.text_stats"]}
```

## 只查看必填參數與可選值

需要確認操作名稱、檔案格式等列舉值時，可在查詢前加上 `options:`。例如要把 CSV 資料交給表格工具，再將查詢結果轉成 JSON，可先查詢輸入和輸出格式。

```sh
agenticos --find-tools 'options:cli.table_query' --json
```

這筆 `matches` 結果會包含以下內容。

```json
{"id":"cli.table_query","options":{"from":["csv","tsv","json","records"],"query":[],"text":[],"to":["csv","tsv","json","records"]}}
```

每個鍵都是必填的字串參數。非空陣列列出允許的字串，`[]` 表示未設定列舉，仍須遵守格式和長度限制。不要把陣列直接當成參數值。沒有參數的工具會回傳 `"options":{}`。需要確認 JSON 內容格式、權限提示或操作副作用時請讀完整工具說明。

- 本機 Agent 可用 `find_tools` 預覽，選定後再以完整 ID 查詢以載入工具。使用 `list_tools` 續頁時，`options` 陣列與 `tools` 順序一致。
- 按需 MCP 的 `agenticos.search` 可傳入 `{"query":"options:first:cli.json_tools|cli.table_query"}`，或指定 `{"query":"options:","names":["json_tools","table_query"]}`。沿用輸入規格預覽的分頁上限，依 `next_offset` 續查。實際調用使用回傳的 `name`。
- MCP 的 `agenticos/describeTools` 及 CLI 的 `--describe-batch` 接受 `"detail":"options"`。別名和重複項目共用當頁索引，無權使用及找不到的工具都對應到 `null`。

```sh
printf '%s\n' '{"names":["json_tools","cli.json_tools","table_query"],"detail":"options"}' |
  agenticos --local-tool --describe-batch --allow json_tools,table_query
```

## 預覽工具的輸入規格

只想知道參數名稱時用 `brief:`。需要確認必填欄位、資料型別或列舉值時用 `schema:`，保留完整輸入規格並略去工具的長說明。若要查閱使用範例、限制或以字串傳入的 JSON 內容格式，請查詢完整定義。

```sh
agenticos --find-tools 'schema:first:cli.json_tools|cli.table_query' --json
printf '%s\n' '{"names":["json_tools","cli.json_tools","table_query"],"detail":"schema"}' |
  agenticos --local-tool --describe-batch --allow json_tools,table_query
```

本機 Agent 的預覽不會載入或執行工具。要載入工具時，用完整名稱再查詢一次，例如 `cli.json_tools`。桌面 `desktop.list_tools` 回傳的 `inputSchemas` 和 `tools` 依位置一一對應。

按需 MCP 的 `agenticos.search` 可傳入 `{"query":"schema:","names":["json_tools","table_query"]}`。指定名稱時，前綴後面請留空。批次介面 `agenticos/describeTools` 和 CLI 的 `--describe-batch` 使用 `"detail":"schema"`，省略時預設為 `full`。兩種模式都遵守原本的權限與分頁限制。

## 一次取得多個工具定義

已知多步任務要用哪些工具時，可以一次查詢 1 至 16 個名稱。每個名稱限 1 至 64 個位元組。CLI 工具可省略 `cli.`，桌面與系統工具須保留 `desktop.` 或 `system.`。

```sh
printf '%s\n' '{"names":["json_tools","cli.json_tools","calculate","text_stats"]}' | agenticos --local-tool --describe-batch --allow json_tools,text_stats
```

這次會收到兩份工具定義，`indexes` 為 `[0,0,null,1]`。依輸入順序讀取索引即可找到當頁 `tools` 中對應的定義。重複名稱共用一份定義，未授權、不存在或目前不可用的項目回傳 `null`。`transformable` 列出可套用轉換步驟的工具。查詢沿用現有權限，只讀取定義。執行前可再用 [批次預檢](mcp-preflight.md) 核對參數。

MCP 用戶端可從 `initialize` 回覆的 `result.capabilities.experimental["agenticos/describeTools"].maxNames` 確認支援程度，再呼叫 `agenticos/describeTools`，將上述 JSON 放入 `params`。使用按需模式的標準 MCP 用戶端也可以直接呼叫搜尋工具。

```json
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"agenticos.search","arguments":{"query":"","names":["json_tools","cli.json_tools","text_stats"]}}}
```

按需搜尋預設每頁三筆，可由伺服器的 `--page-size` 調整，請求的 `limit` 可再縮小頁面。保留原始名稱陣列，將回覆的 `next_offset` 傳入下一次的 `offset`，直到收到 `null`。分頁依輸入位置計算，每頁索引從零開始。

## 補全工具名稱與範本參數

MCP 初始化後可使用 [completion/complete](https://modelcontextprotocol.io/specification/2025-11-25/server/utilities/completion)。CLI 從標準輸入讀取同一份參數，例如以下查詢會建議 `text_stats`，不會執行工具。

```sh
agenticos --local-tool --complete --allow text_stats <<'JSON'
{"ref":{"type":"ref/resource","uri":"agenticos://mcp/tools/{name}"},"argument":{"name":"name","value":"text_"}}
JSON
```

工具名稱支援全形英數和英文大小寫。建議依目前連線的允許與排除清單篩選。啟用 `--defer-tools` 時也可以補全可查詢的工具名稱。每次最多列出 100 筆，若 `completion.hasMore` 為真，可輸入更長的前綴縮小範圍。

範本支援圖片版面的裁切位置、分帳小數位和 JSON 紀錄的識別欄位。以下範例會建議 `/id`。上下文的每個參數都要用字串，輸入中的 JSON 尚未完整時不提供識別欄位。

```json
{"ref":{"type":"ref/prompt","name":"json-record-changes"},"argument":{"name":"key","value":"/"},"context":{"arguments":{"before":"[{\"id\":1},{\"id\":2}]","after":"[{\"id\":2}]"}}}
```

識別欄位必須存在於已提供的每筆紀錄，且字串或整數值在各自的資料集中不能重複。建議只列欄位路徑。仍需確認欄位的意義適合跨版本比對。
