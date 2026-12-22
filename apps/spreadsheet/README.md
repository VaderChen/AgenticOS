# Agentic Office 試算表

## 擷取不重複清單

例如依「門市」和「商品」找出各店每項商品最近一次的進貨數量。若進貨紀錄已依日期由舊到新排列，選「每組最後一筆」即可。程式按列的位置判斷先後，不會自行排序日期。

1. 選取含標題的資料，例如 `A1:C6`。在「常用」的「編輯」選「不重複清單」，也能從「搜尋指令」開啟。
2. 勾選「首列為標題」，在「比對欄位」只勾門市和商品。清單仍會輸出所有欄位，包含數量。
3. 選「每組最後一筆」。預覽會顯示原始列號與輸出列號。例如 `4 → 2` 表示原表第 4 列會成為新清單第 2 列。保留與排除的筆數不含標題。
4. 確認輸出起點，預設為右側的 `D1`。若有既存內容，請移至空白區，或核對標示的新舊值後允許覆寫。無論如何設定，都不能和原表重疊。
5. 按「套用」後可以整批復原和重做，按 Esc 取消。儲存或另存才會寫入檔案。

預設會比較所有欄並保留各組第一筆。選「只出現一次的資料」會排除整組重複資料。完全空白的列會略過，其餘的列即使比對欄為空也會參與分組。清單依保留列在來源中的先後排列。若沒有符合條件的資料，會停止並保留既有內容。

「忽略大小寫」與「去除首尾空白」只影響文字比對。文字 `001` 和數字 `1` 會分開計算。清單保留文字、數字和布林值，公式取重算後的值，日期取底層數值。不複製原表樣式。一次最多選 2,048 格，來源含錯誤值時會指出位置並停止。

### 終端機與本機 MCP

以下在空目錄建立範例，用 `jq` 取得檔案版本，預覽原始列號及修改，再將結果另存。兩個檔名都須尚未使用。

```sh
agenticos --spreadsheet save - "$PWD/進貨紀錄.xlsx" --stdin <<'JSON'
{"paste":{"sheet":0,"row":1,"column":1,"tsv":"門市\t商品\t數量\n信義店\t筆記本\t24\n中山店\t鉛筆\t36\n信義店\t筆記本\t48\n信義店\t鉛筆\t12\n中山店\t鉛筆\t60"}}
JSON
rev=$(agenticos --spreadsheet read "$PWD/進貨紀錄.xlsx" | jq -r .revision)
req=$(jq -nc --arg r "$rev" '{revision:$r,distinct_rows:{sheet:0,row:1,column:1,bottom:6,right:3,columns:[1,2],header:true,keep:"last"}}')
printf '%s' "$req" | agenticos --spreadsheet read "$PWD/進貨紀錄.xlsx" --stdin | jq .distinct
printf '%s' "$req" | agenticos --spreadsheet save "$PWD/進貨紀錄.xlsx" "$PWD/各店最近進貨.xlsx" --stdin
```

上例會取第 1、4、5、6 列，輸出至 `D1:F4`。三筆數量依序為 48、12、60。

一般及按需 MCP 都可先用 `spreadsheet_read` 讀取絕對路徑 `path` 的版本，再將上例 `req` 的 JSON 字串放入 `request` 預覽。核對 `distinct.source_rows`、`distinct.changes` 和 `distinct.unchanged` 後，用 `spreadsheet_save` 加上絕對路徑 `output` 另存，或用 `spreadsheet_update` 更新原檔。版本變更時請重新讀取和預覽。

| `distinct_rows` 欄位 | 意義 |
| --- | --- |
| `sheet`、`row`、`column`、`bottom`、`right` | 工作表從 0 起算，起訖列欄從 1 起算，包含兩端 |
| `columns` | 來源內不重複的工作表絕對欄號，省略時比對全部欄 |
| `keep` | `first` 保留第一筆（預設）、`last` 保留最後一筆、`single` 只留出現一次的列 |
| `header`、`trim`、`ignore_case` | 首列為標題、修剪比對文字、忽略大小寫，預設皆為 `false` |
| `destination` | 同一張表的輸出起點，例如 `{"row":10,"column":6}`。預設在來源右側 |
| `overwrite` | 預設 `false`。若要替換非空白格，先以 `true` 唯讀預覽新舊值，確認後再寫入 |

`source_rows` 包含勾選的標題列。`input_rows`、`kept_rows`、`excluded_rows` 分別為來源、保留及排除筆數，均不含標題。`blank_rows` 已計入排除筆數。此操作與貼上、填滿、文字整理和分欄請分次執行。

## 將一欄文字拆成多欄

例如訂單中的 `001,"鉛筆, 2B",中山店` 可以拆成三格，品名仍為「鉛筆, 2B」，編號保留前導零。介面參考 [Excel 的資料剖析精靈](https://support.microsoft.com/zh-tw/excel/get-started/split-text-into-different-columns-with-the-convert-text-to-columns-wizard)，可同時預覽分隔方式和輸出位置。

1. 選一欄中的連續儲存格，例如 `A2:A5`。在「常用」的「編輯」按「文字分欄」，或從「搜尋指令」找到它。
2. 選擇逗號、定位字元、分號、空格、直線或一個自訂符號。中文全形逗號請選「自訂」再輸入 `，`。可勾選合併連續分隔符號或去除首尾空白。
3. 輸出起點預設為同張表的右鄰，例如 `B2`。也能輸入其他位置，例如 `F20`。在預覽中捲動可查看全部列和欄。先確認標出的原值及新值，若要取代既有資料再勾選允許覆寫。修改設定後需重新確認。
4. 按「套用」後可以整批復原或重做，按 Esc 可取消預覽。按「儲存」或「另存新檔」才會寫入磁碟。

每個來源格算一筆資料。雙引號包住的分隔符號會留在原欄，連續兩個雙引號表示一個引號。換行保留在儲存格內。預設保留連續分隔符號間的空欄，合併時保留首尾空欄及明確引用的空字串。每列不足的欄位補空白，目的範圍內原有的資料可能因此清空。

輸出使用文字，保留 `001`、日期字串及等號開頭的文字。來源若為公式，採用重算後的值。數字和日期取底層數值，不複製其顯示格式。使用錯誤值、引號未成對、整欄都找不到分隔符號或輸出超過 2,048 格時，整批操作會停止。

### 在終端機預覽及另存

在 AgenticOS 終端機的空目錄中執行以下範例。需要 `jq` 且兩個檔名都還沒使用過。先核對預覽列出的變更，再執行最後一行。

```sh
agenticos --spreadsheet save - "$PWD/訂單匯入.xlsx" --stdin <<'JSON'
{"edits":[{"sheet":0,"row":1,"column":1,"input":"匯入清單"},{"sheet":0,"row":1,"column":2,"input":"編號"},{"sheet":0,"row":1,"column":3,"input":"品項"},{"sheet":0,"row":1,"column":4,"input":"門市"},{"sheet":0,"row":2,"column":1,"input":"001,筆記本,信義店"},{"sheet":0,"row":3,"column":1,"input":"002,\"鉛筆, 2B\",中山店"},{"sheet":0,"row":4,"column":1,"input":"003,便利貼,松山店"},{"sheet":0,"row":5,"column":1,"input":"004,資料夾,大安店"}]}
JSON
rev=$(agenticos --spreadsheet read "$PWD/訂單匯入.xlsx" | jq -r .revision)
req=$(jq -nc --arg r "$rev" '{revision:$r,split_text:{sheet:0,row:2,bottom:5,column:1,delimiter:",",destination:{row:2,column:2}}}')
printf '%s' "$req" | agenticos --spreadsheet read "$PWD/訂單匯入.xlsx" --stdin | jq .split
printf '%s' "$req" | agenticos --spreadsheet save "$PWD/訂單匯入.xlsx" "$PWD/訂單分欄.xlsx" --stdin
```

### 本機 MCP

先以 `spreadsheet_read` 讀取 XLSX 絕對路徑 `path`，取回目前的 `revision`。再以相同路徑將上例的 `req` JSON 字串傳入 `request` 預覽。確認 `split.changes` 後可用 `spreadsheet_save` 搭配新檔的絕對路徑 `output` 另存，或用 `spreadsheet_update` 寫回原檔。原檔版本變更時須重新讀取。一般與按需 MCP 使用相同參數。

| `split_text` 欄位 | 意義 |
| --- | --- |
| `sheet`、`row`、`bottom`、`column` | 工作表從 0 起算，列和欄從 1 起算。包含起訖列 |
| `delimiter` | 一個 Unicode 字元，可用 `\t`，不可用雙引號或其他控制字元 |
| `destination` | 選填，指定同一工作表上的起點 `{"row":2,"column":2}`。預設為來源最上格的右鄰 |
| `trim`、`merge_delimiters` | 去除各欄首尾空白、合併連續分隔符號，皆預設關閉 |
| `overwrite` | 預設關閉，若要變更非空白格會拒絕整批操作。明確設為 `true` 可先用唯讀請求檢查新舊值，確認後才能決定是否寫回 |

回覆的 `changes` 只列變更，`unchanged` 列出相同的非空白結果。文字輸入前的單引號代表文字型別，不會顯示在儲存格中。分欄、貼上、填滿和文字整理請分次進行。

## 在選取範圍內連續輸入

拖曳選取多格，或在位址欄輸入 `A1:B3` 並按 Enter。藍框標示目前儲存格，位址欄保留整個範圍。

- Tab 向右移動，到最右側後從下一列左端繼續。
- Enter 向下移動，到最下方後從下一欄頂端繼續。
- Shift + Tab 和 Shift + Enter 反向移動。到達範圍末端會回到開頭。
- 直接打字或按 F2 編輯。按 Tab 或 Enter 提交內容並移動，每次編輯可獨立復原。
- 在格線按 Esc 取消選區，保留目前儲存格。整列、整欄與單格選取沿用原有按鍵。

## 依筆數或百分比找出最高或最低的資料

開啟「檢視」的「篩選」，點選數值欄的標題，再按「排名」。選「最高」或「最低」，選擇「筆數」或「百分比」，輸入整數後按 Enter 或「套用」。再次開啟這一欄可調整筆數或「清除排名」，其他欄位的條件與排序會保留。

例如先選出北區資料，再看營收最高的 10 筆。若第 10、11 名營收相同，兩筆都會留下。預設依原始列序顯示，想讓最高的排在最前面，可在同欄選擇遞減排序。

```sh
agenticos --spreadsheet read /data/業績.xlsx --stdin <<'JSON'
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":501,"right":3,
 "criteria":[{"column":1,"values":["北區"]}],
 "rank":{"column":3,"mode":"top","count":10},
 "sort":[{"column":3,"descending":true}]}}
JSON
```

若要找出營收最高的 11%，把範例的 `rank` 改為 `{"column":3,"mode":"top","percent":11}`。北區若有 30 筆有效數值，30 × 11% 為 3.3，進位取 4 筆。若第 4 名有多人並列，會全部保留。

本機 MCP 的 `spreadsheet_read` 使用同一份 JSON 作為 `request` 字串。一次選一個排名欄，`mode` 為 `top` 或 `bottom`，`count`（1 至 100000 筆）與 `percent`（1 至 100 的整數百分比）擇一。先套用一般條件及出現次數篩選，再依公式重算後的實際數值排名。空白、布林及文字數字不列入排名。排名後才排序和分頁，不修改原檔。查詢候選值（`choices`）時省略 `rank`。

## 依文字篩選

從「檢視」開啟「篩選」，點欄名後把「勾選欄位值」改成「包含」、「開頭是」或「結尾是」。輸入文字，按 Enter 或「套用」。勾選「排除符合項」會保留未符合的列，包含空白列。按「全部」清除此欄條件。文字條件會比對選區中的全部資料列，超過 256 個候選值也適用。

CLI 的 `--spreadsheet read 檔案.xlsx --stdin` 與本機 MCP `spreadsheet_read` 的 `request` 共用以下格式。此例找出第二欄以「北區」開頭，第三欄數值至少 100 的資料列。

```json
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":500,"right":3,"criteria":[{"column":2,"operator":"starts_with","text":"北區"},{"column":3,"min":100}]}}
```

`operator` 支援 `contains`、`starts_with`、`ends_with`，可加 `exclude: true` 反選。比較時將顯示值及非空的 `text` 轉成小寫，保留空格，星號與句點皆視為一般文字。每欄限一組條件。

## 依數值範圍篩選

在「檢視」按「篩選」，點欄名後選「數值範圍」。輸入下限、上限或兩者，再按「套用」。上下限都包含在內。再按一次「數值範圍」可改回勾選清單，按「全部」則清除此欄的條件。點選結果可跳到工作表上的原始位置。篩選不會寫入原檔。

例如第三欄為營收，第一欄為區域。下列 Linux CLI 查詢只顯示北區營收介於 5,000 和 10,000 的資料，依營收由高到低排列。MCP 的 `spreadsheet_read` 使用同一份 JSON 作為 `request` 字串，`path` 填入 XLSX 絕對路徑。

```sh
agenticos --spreadsheet read /data/業績.xlsx --stdin <<'JSON'
{"filter_range":{"sheet":0,"row":1,"column":1,"bottom":61,"right":3,
 "criteria":[{"column":1,"values":["北區"]},{"column":3,"min":5000,"max":10000}],
 "sort":[{"column":3,"descending":true}]}}
JSON
```

每欄只能使用一組條件。數值範圍至少要有一個數字，不能同時傳入 `values` 或 `exclude`。比較時使用重算後的原始數字，略過空白、布林值和文字，包括看起來像數字的文字。以百分比顯示的 25% 應輸入 0.25。日期若以數字儲存，則以試算表序號比較。分頁依 `next_offset` 續查，`row` 保留原始列號。

## 文字整理

選取儲存格或矩形範圍，在「常用」開啟「文字整理」，選擇操作後立即套用到草稿。整批變更可一次復原或重做。每次最多 2,048 格，請選取實際範圍。

| 操作 | mode | 效果 |
| --- | --- | --- |
| 去除首尾空白 | `trim` | 保留文字中間的空白與換行 |
| 合併多餘空白 | `compact` | 去除首尾空白，將中間連續的空白、定位字元或換行轉成一個半形空格 |
| 轉為大寫 | `upper` | 例如將 `Straße` 轉為 `STRASSE` |
| 轉為小寫 | `lower` | 例如將 `SKU-01` 轉為 `sku-01` |
| 單字首字母大寫 | `proper` | 非字母後重新起算，將 `jANE-dOE 42tH` 轉為 `Jane-Doe 42Th` |
| 移除控制字元 | `clean` | 刪除 ASCII 0 至 31，包含換行與定位字元，保留一般空格 |
| 英數轉半形 | `halfwidth` | 將 `００１Ａ` 轉為 `001A`，保留文字型別 |
| 英數轉全形 | `fullwidth` | 將 `AB12` 轉為 `ＡＢ１２`，標點與假名不變 |
| 轉為數值 | `number` | 將文字 `+12.50` 轉為可加總的數值 `12.5` |

轉為數值時先略過首尾空白，接受半形正負號及小數點。整數部分須有數字，整數與小數合計最多 15 位（小數點前的單一零不計）。保留前導零料號、含千分位或貨幣符號的文字、日期和科學記號。純數字編號也會轉換，請只選取要計算的欄位。

兩種空白整理均可處理全形空白，只有空白的儲存格會清空。所有操作只整理文字常數，保留數值、布林值和公式。整理後的 `0012` 和 `=1+2` 仍是文字。除轉為數值外，變動的儲存格會以純文字寫入，若有格內混合字型，建議先另存副本。

在 CLI 或本機 MCP 使用下列請求整理第一張工作表的 A1 至 C20。先用 `spreadsheet_read` 取得版本，再帶入同一版本預覽 `transformed.changes` 的修改前後內容。確認後才用 `spreadsheet_update` 寫回原檔。請分開執行文字整理、貼上與填滿。

```json
{"revision":"讀取時取得的版本","text_transform":{"sheet":0,"row":1,"column":1,"bottom":20,"right":3,"mode":"trim"}}
```

## 線性趨勢

在 A1 至 A3 依序輸入 1、5、3，選取 A1 至 A5，在「常用」選「線性趨勢」，按「向下填滿」。原值保留，A4、A5 會填入 5、6。可一次復原或重做。

每列或每欄分別用最小平方法擬合直線，位置包含空格的距離。至少需兩個數值常數，會補齊選區內的空格，包括兩端。文字、公式與布林值會分段。選區至多 2,048 格，計算方向至少三格。預測結果為常數，來源變更後請清空預測格再填滿。

CLI 和本機 MCP 可用以下請求預覽，確認後以相同版本寫入。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":1,"direction":"down","trend":true}}
```

## 線性內插

例如在 A1 輸入 2，A4 輸入 -4，選取 A1 至 A4，在「常用」選「線性內插」，按「向下填滿」。A2、A3 會填入 0、-2。可一次復原或重做。向上與向下填滿結果一致，向左與向右則逐列內插。

每段空白都必須由兩個數值常數夾住。現有數值保留，文字、公式及其他非數值會中斷該段，不會向選區外尋找數值。結果為數值常數，之後修改端點時需先清除中間值再填滿。循環小數依試算表數值精度儲存。每次最多選 2,048 格，沿填滿方向至少三格。

CLI 與 MCP 可先使用下列請求預覽，確認後用相同版本儲存。填滿模式互斥。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":4,"right":1,"direction":"down","interpolate":true}}
```

## 等比數列

在 A1、A2 分別輸入 `2` 和 `6`，選取 A1 至 A5，在「常用」選擇「等比數列」，按「向下填滿」。A3 至 A5 會填入 `18`、`54`、`162`。若改用 `8` 和 `-4` 起算，後面三格會是 `2`、`-1`、`0.5`。可一次復原或重做。

四個方向都保留沿填滿方向的前兩格，每列或每欄分別推算公比。兩格必須是數值常數，第一格不可為零。至少要有一格目標，選區最多 2,048 格。若任何一列或欄的結果需要循環小數、超出十進位運算範圍或無法保留精度，整次填滿會取消。

CLI 可用 `agenticos --spreadsheet read 報表.xlsx` 取得 `revision`，再把下列請求傳給 `agenticos --spreadsheet read 報表.xlsx --stdin` 預覽。確認後改用 `update` 儲存。MCP 使用 `spreadsheet_read` 和 `spreadsheet_update`，以 JSON 字串傳入 `request`。每次只能啟用一種填滿模式。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":1,"direction":"down","growth":true}}
```

## 日期填滿

在 A1 輸入 `2024-01-31`，選取 A1 至 A4，在「常用」選擇「每月」，按「向下填滿」。接下來三格會是 2 月 29 日、3 月 31 日與 4 月 30 日。每個月都以起始日為準，遇到較短月份只調整當月的日期。

基本選項有每天、週一至週五、每週及每月，分別對應 `date_step` 的 `day`、`weekday`、`week`、`month`。週一至週五只跳過週末，未排除國定假日。請使用不含時間的日期常數。若要保留文字型別，請輸入 `'2024-01-31`。目前不支援寫入採用 1904 日期系統的日期值。

四個方向都沿填滿方向遞增，多列或多欄各自起算。只選一格時會取相鄰來源。填滿會覆蓋目標，可一次復原。選區上限為 2,048 格，每次只能選一種填滿模式。

先用 Linux CLI 的 `agenticos --spreadsheet read` 或 MCP 的 `spreadsheet_read` 取得目前的 `revision`，再帶入下列請求預覽。確認 `filled.changes` 後，用相同版本和請求執行 `agenticos --spreadsheet update` 或 `spreadsheet_update`。MCP 的 `request` 要傳入 JSON 字串。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":4,"right":1,"direction":"down","date_step":"month"}}
```

### 季度、年度和月底結算

在「常用」的填滿選單選擇下列模式，再按填滿方向。起始格保留原值，第一筆新日期從下一期開始。每季沿用起始月份，每年沿用起始月日。這兩種模式都會在短月截短，下一期仍依原始日期推算。

| 選項 | `fill.date_step` | 起始日 | 後續日期 |
| --- | --- | --- | --- |
| 每季 | `quarter` | 2023-08-31 | 2023-11-30、2024-02-29、2024-05-31 |
| 每年 | `year` | 2024-02-29 | 2025 至 2027 年為 2 月 28 日，2028 年回到 2 月 29 日 |
| 月初 | `month_start` | 2023-12-31 | 2024-01-01、2024-02-01、2024-03-01 |
| 月初平日 | `first_weekday` | 2025-01-31 | 2025-02-03、2025-03-03、2025-04-01 |
| 季初 | `quarter_start` | 2024-11-17 | 2025-01-01、2025-04-01、2025-07-01 |
| 季末 | `quarter_end` | 2024-09-14 | 2024-12-31、2025-03-31、2025-06-30 |
| 月底 | `month_end` | 2024-01-15 | 2024-02-29、2024-03-31、2024-04-30 |
| 月底平日 | `last_weekday` | 2024-01-15 | 2024-02-29、2024-03-29、2024-04-30 |

「季初」與「季末」從下一個日曆季度開始。月初遇週末時，「月初平日」會順延到週一。「月底平日」遇到週六或週日會往前移到週五，未套用國定假日。若 A1 已有起始日，以下請求會預覽 A2 到 A13 的十二個結算日。CLI 與 MCP 使用相同的欄位。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":13,"right":1,"direction":"down","date_step":"last_weekday"}}
```

## 編號遞增

在 A1 輸入 `北區2026-009號`，選取 A1 至 A4，在「常用」選擇「編號遞增」，按「向下填滿」。後三格依序為 `北區2026-010號`、`北區2026-011號`、`北區2026-012號`。只遞增最末段連續半形數字，其他文字及較早的數字保持不變。原有位數不足時會進位，例如 `箱999` 的下一格為 `箱1000`。

來源必須是含半形數字的文字常數。純數字編號請先加單引號，例如 `'0009`。填入的編號會以文字儲存，長編號不經浮點轉換。若要計算數值，請選「等差數列」。

向上或向左填滿時從底部或右側開始遞增。多欄向下填滿時各欄獨立起算。沿填滿方向只選一格時，會使用相鄰的來源格。填滿會覆蓋目標內容，可一次復原。整個選區最多 2,048 格，不可同時啟用 `growth`、`date_step`、`series`、`cycle` 或 `blanks_only`。

在 Linux 上用 `agenticos --spreadsheet read` 或 MCP 的 `spreadsheet_read` 取得版本，再用下列請求預覽。確認 `filled.changes` 後，可用相同版本及填滿設定呼叫 `spreadsheet_update`。MCP 的 `request` 請傳入 JSON 字串。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":4,"right":1,"direction":"down","serial":true}}
```

## 循環填滿

在 A1 至 A3 依序輸入「早班」、「晚班」、「休假」，選取 A1 至 A8，在「常用」選擇「循環長度 3」並按「向下填滿」。A4 至 A8 會填入早班、晚班、休假、早班、晚班。最後一輪只填到選區邊界，整次操作可以一次復原。

桌面選單提供 2 至 31 格。向上或向左時，從選區底部或右側開始取值。選取多欄向下填滿時，每欄使用自己的週期內容。複製公式會調整相對參照，固定參照保持不變。**週期中的空白會清除對應目的格的內容**，請先確認選區。

透過 CLI 的 `--spreadsheet read` 或 MCP 的 `spreadsheet_read` 預覽，檢查 `filled.changes` 後以相同版本和填滿條件執行 `spreadsheet_update`。MCP 的 `request` 欄位使用 JSON 字串。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":8,"right":1,"direction":"down","cycle":3}}
```

`cycle` 是沿指定方向的來源格數，至少 2 格，且必須留出至少 1 格要填入的目標。CLI 與 MCP 可指定超過 31 格的週期，整個選區最多 2,048 格。循環模式不能同時啟用 `series` 或 `blanks_only`。

## 只填空白儲存格

選取資料範圍，在「常用」選擇「只填空白」，再點選向下、向上、向右或向左填滿。選單會保留目前模式，可切回「一般填滿」或改用「等差數列」。按住 Alt（Mac 用 Option）點方向鍵可暫時只填空白，按住 Shift 則暫時填入等差數列。Ctrl／⌘ 搭配 D 或 R 仍執行一般填滿。

沿著指定方向，每次遇到有內容的儲存格，就改用該格填補後續空白。每一列或欄各自處理。還沒遇到來源的空白會保留。若沿填滿方向只選一格，來源取自選區外的相鄰儲存格。

例如 A1 到 A5 依序為「北區」、空白、「南區」、空白、空白，向下只填空白後，A2 是「北區」，A4 和 A5 是「南區」。數字 0、只含空格的文字，以及顯示空字串的公式都會作為新來源。複製公式時會調整相對參照。整次填滿可一次復原。

CLI 的 `--spreadsheet read` 和 MCP 的 `spreadsheet_read` 可用以下請求預覽。先讀取檔案並帶入實際的 `revision`，再檢查 `filled.changes`。確認後可用相同請求執行 `spreadsheet_update`。MCP 的 `request` 需傳入序列化的 JSON 字串。

```json
{"revision":"讀取時取得的版本","fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":1,"direction":"down","blanks_only":true}}
```

`blanks_only` 和等差數列 `series` 不能同時啟用。每次選區上限為 2,048 格。

## 全距、四分位距與離群值

選取資料後，底部統計區會顯示下列數值。點選可複製數值，按住 Shift 點選可複製使用絕對參照的公式。若要讓統計跟著原始資料更新，請將公式貼在選區外。

| 統計區 | CLI 與 MCP 欄位 | 用途 |
| --- | --- | --- |
| MAX−MIN | `spread.range` | 最大值減最小值 |
| IQR | `spread.iqr` | 第三四分位數減第一四分位數，採含端點算法 |
| Q1−1.5×IQR | `spread.lower_fence` | 低於此值的資料值得檢查 |
| Q3+1.5×IQR | `spread.upper_fence` | 高於此值的資料值得檢查 |
| COUNT < Q1−1.5×IQR | `outliers.below` | 低於下界的筆數 |
| COUNT > Q3+1.5×IQR | `outliers.above` | 高於上界的筆數 |

例如選取 10、11、12、13、50，全距為 40，四分位距為 2，下界為 8，上界為 16。50 超過上界，可回頭檢查原始紀錄。系統會保留所有資料。

使用下節的 `summary_range` 請求即可取得這六項結果。等於界線的值不計入。當兩條界線都可計算時，`outliers.cells` 按列、欄順序提供前 32 個超界儲存格的 `address` 和 `value`，超過時 `outliers.truncated` 為真，筆數仍含全部資料。無法計算時 `outliers` 為 `null`。

`formulas` 提供同名公式。沒有數值或結果超出數值範圍時，對應欄位為 `null`，省略該公式。只有一個數值時，兩個距離均為零，上下界相同。

## 收支與正負數小計

選取金額欄，底部會分開顯示正數筆數 `COUNT >0`、正數小計 `SUM >0`、負數筆數 `COUNT <0` 和負數小計 `SUM <0`。負數小計保留負號。點選可複製數值，按住 Shift 點選可複製 `COUNTIF` 或 `SUMIF` 公式，貼到選取範圍外即可跟著來源更新。窄視窗可在統計區上下捲動。

例如 A1 到 A4 依序為 55、−20、0 和空白，正負數各一筆，小計分別為 55 和 −20，總和為 35。數值公式會按結果分類。零、文字、布林值、空白和錯誤值都不計入正負兩組。

CLI 的 `--spreadsheet read` 和 MCP 的 `spreadsheet_read` 可用相同的選區參數。MCP 將下面的 JSON 放入 `request` 字串。

```json
{"summary_range":{"sheet":0,"row":1,"column":1,"bottom":4,"right":1}}
```

從 `signs.positive`、`signs.negative` 讀取 `count` 和 `sum`。對應的公式在 `formulas` 物件中的 `positive_count`、`positive_sum`、`negative_count` 和 `negative_sum`。沒有數值時 `signs` 為空物件。若某一組小計超出可表示的數值範圍，該組的 `sum` 為 `null`，並省略小計公式。

## 統計空白格

選取範圍後，在底部點選 `COUNTBLANK` 複製空白格數，按住 Shift 點選可複製含工作表名稱及絕對位址的公式。空白格與回傳空字串的公式都會計入。數字 0、布林值、錯誤值和只含空格的文字都不計入。

例如 A1 是 0、A2 是 `=""`、A3 尚未填寫，選取 A1:A3 會顯示 `COUNTBLANK 2`。CLI 和本機 MCP 可傳入 `{"summary_range":{"sheet":0,"row":1,"column":1,"bottom":3,"right":1}}`，從回應的 `blanks` 取得數量，從 `formulas.blanks` 取得公式。

## 略過空白貼上

更新既有清單時，先複製資料，再選取目的範圍左上角。按住 Shift 點選「常用」工具列的貼上按鈕即可保留空欄對應的儲存格。滑鼠停在按鈕上可查看提示。

| 按住 Shift 點選 | 行為 |
| --- | --- |
| 貼上 | 保留一般貼上的公式與相對參照規則 |
| 只貼上值 | 貼上計算結果，外部文字中的等號不會執行 |
| 轉置貼上 | 交換列和欄，空欄跟著轉置，請先複製資料 |

未按 Shift 時，空欄仍會清除目的格。鍵盤的 Ctrl+Shift+V 或 Command+Shift+V 維持「只貼上值」。空格、數字 0、布林值 FALSE 和公式都算內容。復原只會回復這次實際修改的儲存格。

## 選擇性貼上與批次調價

例如要把 B2 到 B4 的單價全部調高 5%，先在空格輸入 `1.05` 並複製該格。選取 B2 到 B4，開啟「常用」的「選擇性貼上」，選「乘以複製值」。也可在格線按 Ctrl+Alt+V 或 Command+Option+V。快捷鍵不會接管公式列的文字貼上。

預覽會顯示目的範圍、變更格數及前三筆差異。若 B2 原有 120，預覽會顯示 `120 × 1.05 → 126`。確認後按「套用」，整批可一次復原或重做。Esc 或「取消」會關閉對話框，不套用這次貼上。要寫入檔案仍須儲存。

- 開啟對話框時讀取一次剪貼簿。請先複製資料，剪下的資料請用一般貼上。
- 預設只貼上值。直接貼上時可取消勾選，讓來源公式依目的地調整相對參照。外部文字若包含等號開頭的內容，請先確認來源可信。
- 選取多格時預設「重複填滿選區」。選區的高和寬須分別為來源高度和寬度的整數倍。勾選轉置時先交換列、欄，再重複填入。不重複時從選區左上角貼上一份。
- 運算以目的格為左側，來源使用複製當時的數值。減法為「原值減複製值」，除法為「原值除以複製值」。空白視為零，勾選「略過空白」會保留來源空格對應的目的格。直接貼上的空白會清除目的格。
- 目的格若有數值公式，會保留原本的參照並加上運算。若參照的資料也在本次修改範圍，公式會依整批更新後的值重新計算。預覽中以 ƒ 標示這類格子，移到數值上可查閱公式。
- 運算請使用十進位數字，最多 15 位有效數字。除法結果取 15 位有效數字。編號、文字、布林值、除以零、精度不足或運算結果無效時，整批取消。日期格式的數值格使用底層序號運算，原有儲存格格式會保留。

### 本機指令範例

在 AgenticOS 終端機執行。第一行建立新檔，第二行取得版本，後續指令先預覽再另存新檔。範例使用 `jq`，兩個檔名都應尚未存在。

```sh
printf '%s' '{"paste":{"sheet":0,"row":2,"column":2,"tsv":"120\n60\n40"}}' | agenticos --spreadsheet save - "$PWD/採購.xlsx" --stdin
rev=$(agenticos --spreadsheet read "$PWD/採購.xlsx" | jq -r .revision)
req=$(jq -nc --arg r "$rev" '{revision:$r,paste:{sheet:0,row:2,column:2,bottom:4,right:2,tsv:"1.05",operation:"multiply"}}')
printf '%s' "$req" | agenticos --spreadsheet read "$PWD/採購.xlsx" --stdin | jq .pasted
printf '%s' "$req" | agenticos --spreadsheet save "$PWD/採購.xlsx" "$PWD/調價後.xlsx" --stdin
```

### Agent 參數

本機 MCP 可在 `spreadsheet_read` 的 `request` JSON 字串中提供同一份要求。核對 `pasted.changes` 後用 `spreadsheet_save` 指定 `output` 另存，或以 `spreadsheet_update` 寫回原檔。請保留原版本，版本衝突時重新讀取與預覽。

| `paste` 欄位 | 用途 |
| --- | --- |
| `bottom`、`right` | 同時指定選區末列與末欄，含兩端。省略時只貼一份。工作表從 0 起算，列與欄從 1 起算。 |
| `operation` | 可選 `add`、`subtract`、`multiply`、`divide`。省略時直接貼上。運算的 `tsv` 請提供數值快照，不接收原始公式。 |
| `transpose`、`skip_blanks` | 分別控制轉置與略過來源空白，預設皆為 false。 |

運算預覽的每筆變更保留 `before`、`after`，並以 `operand` 回傳運算使用的來源數字字串。目的格為公式時還會附上 `before_value` 與 `after_value`。使用 `copy_range` 時可指定 `include_values:true`，將回覆中的 `values.tsv` 與 `values.origin` 一起傳給 `paste`，避免將編號文字當成數值。平鋪後最多 2,048 格，包含略過的空格，整批復原資料最多 512 KiB。

## CLI 與本機 MCP

以下範例建立一份新活頁簿。在第一張工作表的 A1 保留公式，B1 寫入文字編號 00123。

```sh
agenticos --spreadsheet save - "$PWD/清單.xlsx" --stdin <<'JSON'
{"edits":[{"sheet":0,"row":1,"column":1,"input":"=2+3"}],"paste":{"sheet":0,"row":1,"column":1,"tsv":"\t00123","values_only":true,"skip_blanks":true}}
JSON
agenticos --spreadsheet read "$PWD/清單.xlsx"
```

MCP 的 `spreadsheet_read`、`spreadsheet_save` 和 `spreadsheet_update` 都接受相同的 `paste` 物件，放在 `request` JSON 字串中。修改既有活頁簿時，先讀取 `revision`，帶入版本和貼上參數預覽 `pasted.changes`，確認後以相同版本另存或寫回。一次最多 2048 格，包含略過的空欄。全部為空欄時，預覽的變更清單為空。

## 就近填滿空白

在「常用」選擇「就近填滿空白」，再按填滿方向。向下或向上時每欄獨立處理，向右或向左時每列獨立處理。只使用選區內原本有內容的儲存格。首尾的空格也會補齊，整列或整欄都沒有來源時則保留空白。公式會調整相對參照，顯示為空字串的公式仍是有效來源。

例如 A2 是「北」，A4 是「南」，選取 A1 至 A5 後向下填滿，結果依序是「北、北、北、南、南」。若從相同的原始資料向上填滿，正中間的 A3 會取「南」。距離相同時以沿填滿方向先遇到的來源為準。

CLI 和 MCP 的 `spreadsheet_read` 可先預覽下列要求，確認後將同一份要求和原始 `revision` 交給 `spreadsheet_update`。填滿方向至少選取兩格，選區最多 2048 格。請勿同時指定其他填滿模式。

```json
{"fill":{"sheet":0,"row":1,"column":1,"bottom":5,"right":1,"direction":"down","nearest":true}}
```
