# 表格比對

在「辦公」類別開啟「表格比對」，選 CSV 或 TSV，將含標題的兩份資料貼到原表和新表。從試算表複製多欄時通常選 TSV。勾選能唯一識別每筆資料的欄位，例如「倉庫」與「料號」，再按「比對」。可單看新增、刪除或修改，複製 JSON 會包含目前篩選的全部頁面。剪貼簿不可用時可手動複製已選取的文字。

## 只核對指定欄位

例如兩份庫存匯出表的備註欄與時間欄不同，仍可依料號核對數量。勾選「只比對指定欄位」，再勾選兩表共有的「數量」。識別欄會自動保留。未勾選欄位的變化不計入修改，新增與刪除的明細也只顯示識別欄和選定欄。交換表格後會保留仍適用的選項。

CLI、MCP 工具 `table_compare` 和 `table-review` 工作範本使用相同的 `compare_columns` 設定。下例回報料號 01 的數量從 2 改為 3，輸出不含備註與時間。

```sh
agenticos --table-compare <<'JSON'
{"before":"料號,數量,備註\n01,2,盤點","after":"時間,數量,料號\n08:00,3,01","keys":["料號"],"compare_columns":["數量"]}
JSON
```

指定欄位不可空白、重複或包含識別欄，且必須同時存在於兩表。輸出依原表欄序排列，`key` 則依 `keys` 的順序排列。輸入仍包含完整原始資料，所有列都會驗證欄數與識別值。若不希望工具收到特定欄位，請在送入前移除。

## 按欄設定數值容差

比對金額、重量或儀表讀數時，勾選「數值容差」。各欄留空會逐字比對，填入 `0` 會把 `03` 和 `3.00` 視為相同。填入 `0.01` 時，只要兩個數字的絕對差不超過 0.01 就算相同。識別欄始終按原文比對。窄視窗會把識別值放在各筆異動上方，方便並排閱讀原值與新值。

```sh
agenticos --table-compare <<'JSON'
{"before":"料號,金額,件數\n01,19.99,03\n02,30,1","after":"料號,金額,件數\n01,20.00,3\n02,30.02,1","keys":["料號"],"tolerances":{"金額":"0.01","件數":"0"}}
JSON
```

只有料號 02 的金額算修改。MCP 工具 `table_compare` 和工作範本 `table-review` 接受相同的 `request` JSON 字串。輸出的 `tolerances` 保留指定規則，`changed_counts`、欄位篩選及摘要都套用相同規則，明細保留原始文字。

容差使用無正負號的十進位字串，只能指定參與比對的非識別欄。整數部分為 1 至 20 位，小數點後最多 12 位，資料值可帶正負號。任一值空白、超出位數、含空格、千分位、指數或其他文字時，該格改用原文比對。請將編碼、帳號等需要區分前導零的欄位留空。

## 命令列與本機 Agent

```sh
agenticos --table-compare <<'JSON'
{"before":"ID,qty\n01,2\n02,1","after":"qty,ID\n3,01\n5,03","keys":["ID"]}
JSON
```

同一份 JSON 轉為字串後交給本機工具 `table_compare` 的 `request`。可用 MCP 的 `tools/call`，也可以透過 `agenticos/calculateFlow` 引用 `/summary/changed` 或 `/changes`。本例會列出一筆修改、一筆刪除及一筆新增。

省略 `compare_columns` 時，兩表需有相同且不重複的欄名，允許換序。識別值不可空白或重複，改動識別值會視為刪除舊列並新增一列。文字區分大小寫、前導零及空格。雙引號內可以含換行，兩個連續雙引號代表一個雙引號。所有內容都當作文字，不計算公式。

輸入 JSON 最多 64 KiB。每份表格最多 64 欄、4096 筆資料、含標題共 32768 格。GUI 每頁 20 筆，複製時異動明細最多 1 MiB。CLI 與 MCP 的 `format` 可填 `csv` 或 `tsv`，`filter` 可選 `all`、`added`、`removed`、`changed`。摘要包含未變更筆數，明細只列出異動。每頁預設 50 筆，`limit` 可設 1 至 100，回覆接近 64 KiB 時會提前分頁。保持原查詢條件，把 `next_offset` 填入下一次的 `offset`，直到回傳 null。

Agent 可用 MCP 工作範本 `table-review` 核對異動，範本只會要求唯讀比對，單一參數字串上限 32 KiB。若資料較大，直接呼叫 `--table-compare`。本機範例使用以下指令。

```sh
agenticos --local-tool --run-prompt table-review '{"request":"{\"before\":\"ID,v\\n01,2\",\"after\":\"ID,v\\n01,3\",\"keys\":[\"ID\"]}"}'
```

### 依欄位檢查修改

結果依各欄修改筆數由多到少排序，色條表示該欄在所有修改列中所占的比例。點欄名可查看該欄有修改的列，並保留同列的其他異動。再點一次可查看全部修改列。複製 JSON 會保留目前篩選條件與跨頁明細。

```sh
agenticos --table-compare - <<'JSON'
{"before":"ID,Qty,Memo\n01,2,A\n02,1,B","after":"Memo,ID,Qty\nX,01,3\nB,02,3","keys":["ID"],"changed_column":"Memo"}
JSON
```

MCP 工具 `table_compare` 的 `request` 使用相同 JSON 字串。上例的 `changed_counts` 為 `[0,2,1]`，依 `columns` 欄序計算，識別欄固定為 0。新增、刪除不計入各欄修改筆數。只有 01 符合篩選，明細仍列出 Qty 與 Memo。指定的欄必須是參與比對的非識別欄，僅能搭配 `all` 或 `changed`。篩選與分頁不影響整表統計。
