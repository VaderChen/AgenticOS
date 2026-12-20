# 文字比對

在「開發工具」開啟「文字比對」。將原文放在左側、新版放在右側，按「比對」或 Ctrl + Enter。Mac 也能用 ⌘ + Enter。可選前後各 0 到 20 行，使用「上一處」和「下一處」檢視不同區塊。

## 定位行內變更

當一段連續變更的增刪行數相等，工具依序配對原文與新版，以深色底和底線標出兩行之間不同的範圍。細直線表示這一側的範圍長度為零。例如 `30 秒` 改成 `300 秒`，新版標出多出的 `0`。同一行有多處修改時，各段分開標示，保留中間相同的文字。配對前會先套用目前的比對選項，定位時使用實際原文。

從複製格式選「行內變更 (JSONL)」可只複製位置，不含原文。CLI 可用以下命令取得相同資料。

```sh
agenticos --text-diff --output spans old.txt new.txt
agenticos --text-diff --output segments old.txt new.txt
```

本機 MCP 可呼叫 `data_pipeline` 並提供以下參數。

```json
{"text":"30 秒\n","steps":"[{\"op\":\"text_diff\",\"right\":\"300 秒\\n\",\"output\":\"spans\"}]"}
```

本例的 `column` 是 3，`old_chars` 是 0，`new_chars` 是 1。欄位從 1 開始，長度按 Unicode 碼點計算。定位字元算一個碼點，組合字或由多個碼點組成的表情可能占多個位置。行末 LF 不計入長度，`old_lf` 和 `new_lf` 分別表示兩行有無 LF。CLI 讀取 CRLF 時，CR 仍算一個碼點，瀏覽器文字框會將換行正規化為 LF。

選「分段變更 (JSONL)」或把上述步驟的 `output` 改為 `segments`，會保留 `spans` 的整體範圍，另附 `segments` 陣列。每段用 `old_column`、`new_column` 分別標出兩側起點，並列出各自的 `old_chars` 和 `new_chars`。例如 `😀甲共同乙尾` 改成 `😀AB共同丙尾`，第二段從原文第 5 欄、新版第 6 欄開始。扣除相同前後綴後，若兩側都有內容且合計超過 4096 個碼點，或需超過 64 次字元增刪，則合併為單段並標記 `coarse: true`。

行數不相等、純插入、純刪除或大量變更而採用整段替換時，僅回傳原有的 `ranges` 行範圍，不提供 `column`。可用 `--hunks` 或轉換步驟的 `hunks` 篩選區塊，輸出保留來源行號。原有差異檔與合併文字格式不受影響。

## 匯出給 Git 使用

複製格式選「差異檔」時，在「Git 相對路徑」填入專案內的檔案位置，例如 `docs/使用 說明.md`。選好要保留的區塊後按「複製」。留白時標頭仍用 `a/text`、`b/text`。工具只將路徑寫入標頭，不會自動帶入來源檔名，也不會讀寫該路徑。

下例在專案根目錄產生差異檔，再由 Git 檢查能否套用。保留預設的三行前後文即可。若將前後文設為零，Git 通常需要額外的 `--unidiff-zero` 選項。

```sh
agenticos --text-diff --patch-path 'docs/使用 說明.md' 'docs/使用 說明.md' 新版.md > change.patch
git apply --check change.patch
```

Agent 可呼叫本機 MCP 工具 `data_pipeline`，以下為工具參數。

```json
{"text":"舊版\n","steps":"[{\"op\":\"text_diff\",\"right\":\"新版\\n\",\"patch_path\":\"docs/使用 說明.md\"}]"}
```

`patch_path` 僅適用於 `patch` 格式，限 1,024 個 UTF-8 位元組。使用斜線分隔目錄，不接受絕對路徑、空白路徑段、`.`、`..`、`.git`、控制字元、反斜線、冒號或雙引號。各段開頭與結尾不可有空白，結尾不可有句點。

## 依變更類型選取

有兩處以上的差異區塊時，可在「區塊」選單直接選「插入」、「刪除」或「替換」。不需輸入關鍵字。「上一處」和「下一處」只走訪命中區塊。在選單按 Esc 可將結果轉為編號，再手動調整。按「反選」可保留其餘區塊。

系統以未變更的行分隔各段。整段只有新增行時屬於插入，只有刪除行時屬於刪除，同一段同時有增刪行時屬於替換。行數可以不同。檔尾缺少換行的標記不會切斷一段變更。

前後文可能讓同一區塊涵蓋多段變更。只要其中一段符合類型，就選取整個區塊。若只想套用指定類型，將前後文設為 0 再比對。以下兩例分別只合併替換內容、排除純刪除區塊。兩者都只輸出到標準輸出。

```sh
agenticos --text-diff --context 0 --hunks kind:replace --output merged old.txt new.txt
agenticos --text-diff --context 0 --hunks '!kind:delete' old.txt new.txt
```

MCP 工具 `text_diff_select`、CLI 的 `--hunks` 和 `text_diff` 轉換步驟的 `hunks` 均支援 `kind:insert`、`kind:delete`、`kind:replace`，可在前方加 `!` 排除命中區塊。

## 依來源行號選取

若編譯器指出新版第 12 至 18 行和第 25 行有問題，可在「區塊」選單選「新版行號」，輸入 `12-18,25`。只有指定範圍內的新增行會命中。檢查刪除內容時改選「原文行號」。兩側均從第 1 行起算，不受前方插入或刪除影響。只命中未修改的前後文時不選取任何區塊。

命中一行就保留同一區塊的全部變更。前置 `!` 會排除整個命中區塊。若要分開相鄰的變更，可先把前後文設為 0 再比對。按 Esc 可將結果轉成區塊編號。

```sh
agenticos --text-diff --context 0 --hunks 'new:12-18,25' old.txt new.txt
agenticos --text-diff --context 0 --hunks '!old:7' --output merged old.txt new.txt
```

MCP 工具 `text_diff_select` 和 `text_diff` 轉換步驟的 `hunks` 欄位使用相同語法。行號需在對應來源範圍內，各範圍不能重疊。

## 搜尋變更內容

有兩處以上的變更時，在「區塊」下拉選單切換到「全部變更」、「只搜新增」或「只搜刪除」。輸入文字後會選取含有該文字的完整區塊。「上一處」和「下一處」只走訪符合的區塊。清空搜尋文字恢復全選，按 Esc 則保留搜尋結果並切回編號模式。可再按「反選」排除這些區塊。

搜尋會逐行比對原始增刪文字，區分大小寫並保留空白，不搜尋未改動的前後文。比對時的忽略大小寫及空白選項只影響哪些行算作變更。只搜新增時，複製差異檔仍會保留同一區塊中的刪除行，以便套用。若只需要新增文字，請另選「新增行」複製格式。

CLI 的 `--hunks`、MCP 的 `text_diff_select` 和 `text_diff` 轉換步驟的 `hunks` 均支援 `changed:文字`、`added:文字`、`removed:文字`。第一個冒號後為非空單行原文，可包含冒號和逗號。前置 `!` 可排除命中區塊。第一例只套用新增行含有「到期日」的區塊，第二例排除刪除行含有「備註」的區塊。

```sh
agenticos --text-diff --context 0 --hunks 'added:到期日' --output merged old.txt new.txt
agenticos --text-diff --context 0 --hunks '!removed:備註' old.txt new.txt
```

## 批次選取區塊

比對結果有兩處以上變更時，在「區塊」欄輸入編號就會即時更新選取範圍。「反選」會交換已選和未選的區塊。手動勾選時，欄位會自動把連續編號縮寫成範圍。

| 輸入 | 選取結果 |
|---|---|
| `1-3,6` | 第 1 至 3 處和第 6 處 |
| `!2-4,7` | 除了第 2 至 4 處和第 7 處以外的所有變更 |

編號從 1 起算。範圍包含頭尾，驚嘆號只放在整串開頭。編號不可超出區塊總數，區間不能倒序或重疊。輸入無效時會暫停複製，按 Esc 可回到最近一次有效的選取。調整前後行數可能合併或拆開區塊，重新比對時會恢復全選。

CLI 的 `--hunks`、MCP 的 `text_diff_select` 和 `text_diff` 轉換步驟都支援相同語法。例如保留第二至第四處的原文，套用其他變更。

```sh
agenticos --text-diff --context 0 --hunks '!2-4' --output merged old.txt new.txt
```

若排除全部區塊，桌面會停用複製。命令列的差異檔為空，合併結果為原文。JSON 中的 `equal` 表示原始比對結果是否相同，`hunks` 是選取後的區塊數。

## 只取得變更行號

在「複製格式」選「變更行號 (JSONL)」，勾選要檢查的區塊再複製。每段連續變更輸出一行 JSON，不包含原文。若同一區塊中間有未修改的行，會分成多筆紀錄。

```sh
agenticos --text-diff --context 0 --output ranges old.txt new.txt
```

例如原文是兩行 `甲`、`乙`，新版在最前面插入一行，再把 `乙` 換成兩行。輸出如下。

```jsonl
{"hunk":1,"old_start":1,"old_count":0,"new_start":1,"new_count":1}
{"hunk":2,"old_start":2,"old_count":1,"new_start":3,"new_count":2}
```

`hunk` 是區塊編號。`old_start` 與 `new_start` 是原文與新版各自的起始行，從 1 起算。`old_count` 與 `new_count` 為各自的行數。行數為 0 代表該行前的插入位置，檔尾則為總行數加 1。使用 `--hunks 2` 時只會得到第二筆，原本的編號和行號都會保留。

本機 MCP 可用 `text_diff_ranges`，從結果的 `text` 讀取 JSONL。相同內容回傳空字串。要篩選區塊或忽略空白，可在 `data_pipeline` 的 `text_diff` 步驟設定 `"output":"ranges"`。

```json
{"name":"text_diff_ranges","arguments":{"left":"甲\n乙\n","right":"新\n甲\n丙\n丁\n","context":"0"}}
```

## 取得合併後的全文

把「複製格式」設成「合併結果」，勾選要採用的區塊後按「複製」。未選取的區塊保留原文，已選取的區塊採用新版的增刪。原文與新版輸入欄不會被覆寫。若只想採用部分相鄰變更，可把前後行數調成 0 再選取。

例如只套用第一和第三處變更，將完整結果寫到另一個檔案。

```sh
agenticos --text-diff --context 0 --hunks 1,3 --output merged old.txt new.txt > merged.txt
```

Agent 可在 MCP 的 `data_pipeline` 或 `transform_tool_result` 中使用以下步驟，輸入是含有 `old` 和 `new` 兩個文字欄位的 JSON。

```json
[{"op":"text_diff","pointer":"/old","right":{"pointer":"/new"},"context":0,"hunks":"1,3","output":"merged"}]
```

## 只複製新增行或刪除行

在「比對」旁選擇「新增行」或「刪除行」，按「複製」即可取得已勾選區塊的純文字。內容依檔案順序排列，保留縮排、空白行與檔尾換行狀態。選取範圍內沒有對應的行時，複製按鈕會停用。要重新套用變更，請選預設的「差異檔」。

```sh
agenticos --text-diff --output added old.txt new.txt
agenticos --text-diff --context 0 --hunks 1,3 --output removed old.txt new.txt
```

MCP 的 `data_pipeline` 和 Agent 的 `transform_tool_result` 可在 `text_diff` 步驟指定 `output`。例如以下步驟從同一份 JSON 比對兩個欄位，再去除重複的新增行。

```json
[{"op":"text_diff","pointer":"/old","right":{"pointer":"/new"},"output":"added"},{"op":"text_lines","mode":"unique"}]
```

## 忽略大小寫

比對日誌或標題時，可勾選「忽略大小寫」，並搭配任一空白模式。預設仍區分大小寫。比對時把每行轉成 Unicode 小寫，未變更的行保留原文寫法，變更行採用新版全文。例如原文為 `Status`、新版為 `STATUS` 時，合併結果保留 `Status`。這項設定不會把 `ß` 和 `ss` 視為相同。程式識別字若區分大小寫，建議保留預設設定。

```sh
agenticos --text-diff --ignore-case --whitespace trailing old.txt new.txt
```

在 MCP 的 `data_pipeline`、Agent 的 `transform_tool_result` 或 CLI 的 `--transform` 使用下列步驟，可從同一份 JSON 取得兩側文字並輸出合併結果。

```json
[{"op":"text_diff","pointer":"/old","right":{"pointer":"/new"},"ignore_case":true,"whitespace":"trailing","output":"merged"}]
```

## 忽略排版空白

比對前可在前後行數旁選擇空白處理方式。切換模式會重新比對，區塊編號與選取狀態也會重新計算。

| 桌面選項 | CLI 與 MCP 的 `whitespace` | 比對方式 |
| --- | --- | --- |
| 精確比對 | `exact` | 預設，保留所有差異 |
| 忽略行首空白 | `leading` | 只忽略行首的半形空格與 Tab，仍比對行內與行尾空白 |
| 縮排寬度 · Tab 2、4、8 | `tabs2`、`tabs4`、`tabs8` | 依定位點比較行首縮排的寬度，保留行內和行尾空白 |
| 忽略行尾空白 | `trailing` | 保留縮排，略過行尾的半形空格與 Tab |
| 忽略首尾空白 | `edges` | 略過縮排與行尾空白，保留行內空白 |
| 合併連續空白 | `collapse` | 將連續的半形空格與 Tab 當成一個空格，忽略行尾空白。行首或詞間從有空白變成無空白時仍會標示差異 |
| 忽略所有空白 | `all` | 略過整行內的半形空格與 Tab，包括詞與詞之間的空格 |

非精確模式都把 CRLF 和 LF 視為相同，仍會辨別新增的空白行、全形空格與檔尾有無換行。Python 等依賴縮排的程式碼建議採用精確比對或只忽略行尾空白。

例如選 Tab 4，行首一個空格加一個 Tab 會前進到第 4 欄，與四個空格等寬。四個空格後再加一個 Tab 則會前進到第 8 欄。輸入區及差異預覽會一起調整 Tab 寬度。

差異檔會保留原文中比對相同的行，實際變更的行則完整採用新版。反向還原時，請用套用差異檔後的結果。變更量過大而整段替換時，替換區內的空白也會一起更新。

```sh
agenticos --text-diff --whitespace tabs4 old.txt new.txt
agenticos --text-diff --whitespace trailing old.txt new.txt
agenticos --text-diff --whitespace edges --context 0 --hunks 1,3 old.txt new.txt
```

本機 MCP 可呼叫 `text_diff_whitespace`。下例只會將第二行的 `old` 改成 `new`，第一行沿用原來的縮排。

```json
{"name":"text_diff_whitespace","arguments":{"left":"  title\nold\n","right":"title\nnew\n","context":"3","whitespace":"edges"}}
```

透過 `--transform` 或 `data_pipeline` 的 `text_diff` 步驟，也可同時設定 `whitespace` 與 `hunks`。

## 只複製部分變更

比對出多個區塊時，預設全選。切換到不想匯出的區塊，取消勾選「包含此區塊」，再按「複製」。若只需要少數變更，可以先按「全部取消」，再逐一勾選。未選取任何區塊時無法複製。變更輸入或前後行數後，重新比對會重設選取狀態。

區塊依原文順序從 1 編號。前後行數越多，鄰近的變更越容易合併成同一區塊。若要分開選取，請調低前後行數。匯出時會重新計算所選區塊的行號，套用後只會包含選取的變更。反向還原時，請使用套用這份差異後的文字。

以下指令從三處變更中保留第一處和第三處。兩次比對請使用相同的檔案與前後行數。

```sh
agenticos --text-diff --context 0 old.txt new.txt
agenticos --text-diff --context 0 --hunks 1,3 old.txt new.txt > selected.diff
agenticos --text-patch old.txt selected.diff
```

## 從新版還原原文

1. 將新版文字貼到右側，按「套用差異檔」。
2. 選「新版 → 原文」，貼入統一格式差異，按「預覽」。
3. 確認後按「取代原文內容」。左側會顯示還原結果，右側保留新版。取消時兩側內容都不變。

每次開啟對話框預設為「原文 → 新版」。切換方向或修改差異後需重新預覽。瀏覽器文字框會統一換行，若要保留 CRLF 請使用命令列。

## 命令列

以下範例用同一份差異檔產生新版和還原原文。兩個方向都會把結果送到標準輸出，差異檔中的路徑只用來識別格式。

```sh
agenticos --text-diff old.txt new.txt > change.diff
agenticos --text-patch old.txt change.diff
agenticos --text-patch --reverse new.txt change.diff
```

每份輸入和結果文字限 UTF-8、256 KiB、16,384 行，差異檔限 2 MiB。只接受單一文字的差異。核對範圍是區塊行號、輸入側變更行和差異檔內的上下文。若前後行數設為零，純插入的區塊只剩位置可以核對。差異檔未列出的內容沿用輸入文字。空差異會原樣回傳輸入。

## 本機 Agent 和 MCP

先用 `text_diff` 取得所有變更，再把相同的文字與前後行數交給 `text_diff_select`。`hunks` 是以逗號分隔的編號或範圍字串。重複或不存在的編號會使整次查詢失敗。下例會插入第一行並更改末行，保留中間的 `b`。使用 `--transform` 或 `data_pipeline` 時，也能在 `text_diff` 步驟加上 `"hunks":"1,3"`。

```json
{"name":"text_diff_select","arguments":{"left":"a\nb\nc\nold","right":"insert\na\nc\nnew","context":"0","hunks":"1,3"}}
```

`text_patch` 由原文產生新版，`text_patch_reverse` 由新版還原原文。兩者都接受 `text` 和 `patch` 字串，各限 32 KiB。下例還原後的文字為「舊版」加上一個換行。

```json
{"name":"text_patch_reverse","arguments":{"text":"新版\n","patch":"--- a/text\n+++ b/text\n@@ -1 +1 @@\n-舊版\n+新版\n"}}
```

結果包含 `text`、區塊數 `hunks` 和依實際操作方向計算的新增、刪除行數 `added`、`removed`。在 `--transform` 或按需 MCP 的 `steps` 中使用 `text_patch`，設定 `reverse` 為 `true` 可從同一份 JSON 讀取新版和差異。

```json
[{"op":"text_patch","pointer":"/new","patch":{"pointer":"/delta"},"reverse":true}]
```
