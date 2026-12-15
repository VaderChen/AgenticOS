# Agentic Office 試算表

## 文字整理

選取儲存格或矩形範圍，在「常用」開啟「文字整理」，選擇操作後立即套用到草稿。整批變更可一次復原或重做。每次最多 2,048 格，請選取實際範圍。

| 操作 | mode | 效果 |
| --- | --- | --- |
| 去除首尾空白 | `trim` | 保留文字中間的空白與換行 |
| 合併多餘空白 | `compact` | 去除首尾空白，將中間連續的空白、定位字元或換行轉成一個半形空格 |
| 轉為大寫 | `upper` | 例如將 `Straße` 轉為 `STRASSE` |
| 轉為小寫 | `lower` | 例如將 `SKU-01` 轉為 `sku-01` |

兩種空白整理均可處理全形空白，只有空白的儲存格會清空。所有操作只整理文字常數，保留數值、布林值和公式。整理後的 `0012` 和 `=1+2` 仍是文字。變更的文字會以純文字寫入，若有格內混合字型，建議先另存副本。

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
| 月底 | `month_end` | 2024-01-15 | 2024-02-29、2024-03-31、2024-04-30 |
| 月底平日 | `last_weekday` | 2024-01-15 | 2024-02-29、2024-03-29、2024-04-30 |

「月底平日」遇到週六或週日會往前移到週五，未套用國定假日。若 A1 已有起始日，以下請求會預覽 A2 到 A13 的十二個結算日。CLI 與 MCP 使用相同的欄位。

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

## CLI 與本機 MCP

以下範例建立一份新活頁簿。在第一張工作表的 A1 保留公式，B1 寫入文字編號 00123。

```sh
agenticos --spreadsheet save - "$PWD/清單.xlsx" --stdin <<'JSON'
{"edits":[{"sheet":0,"row":1,"column":1,"input":"=2+3"}],"paste":{"sheet":0,"row":1,"column":1,"tsv":"\t00123","values_only":true,"skip_blanks":true}}
JSON
agenticos --spreadsheet read "$PWD/清單.xlsx"
```

MCP 的 `spreadsheet_read`、`spreadsheet_save` 和 `spreadsheet_update` 都接受相同的 `paste` 物件，放在 `request` JSON 字串中。修改既有活頁簿時，先讀取 `revision`，帶入版本和貼上參數預覽 `pasted.changes`，確認後以相同版本另存或寫回。一次最多 2048 格，包含略過的空欄。全部為空欄時，預覽的變更清單為空。
