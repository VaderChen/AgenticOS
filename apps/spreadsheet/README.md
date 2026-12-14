# Agentic Office 試算表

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
