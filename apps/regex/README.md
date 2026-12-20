# 正規表示式測試

在「開發工具」開啟「正規表示式測試」。輸入模式和文字後，按「執行」或 Ctrl／⌘ + Enter。點開單筆結果可查看群組與反白位置。原文會保留在視窗中。

## 純文字搜尋與取代

勾選「純文字」即可直接輸入路徑、括號或運算符號。取代文字中的 `$1` 與 `$$` 都會原樣保留。仍可忽略大小寫、指定取代筆次、切分或篩選整行。這時只有群組 0，使用「依範本擷取」時仍可用 `$0` 展開完整比對。

```sh
printf '%s' 'C++ 與 c++' | agenticos --regex 'C++' --flags il --replace '$1'
```

結果預覽為 `$1 與 $1`。本機 MCP 的 `regex_test` 請在 request JSON 字串中指定 `"flags":"il"`。資料轉換步驟也接受相同旗標。

## 擷取單一群組

選「擷取群組清單」保留每筆值，或選「擷取不重複的值」按首次出現順序去重。群組可填 `0` 取得整筆比對，也可填群組編號或名稱。結果與複製使用全文，切換頁面只改變反白範圍。未參與比對的群組會輸出 `null`，符合空字串則為 `""`。即使比對時忽略大小寫，去重仍保留大小寫不同的原文。

例如從日誌依序擷取狀態碼。

```sh
printf '%s' 'status=404 status=200 status=404' |
  agenticos --regex 'status=(?P<code>[0-9]+)' --unique code
```

輸出中的 `values` 為 `["404","200"]`。換成 `--values code` 則為 `["404","200","404"]`。本機 MCP 工具 `regex_test` 接受以下內容作為 `request` JSON 字串。

```json
{"pattern":"status=(?P<code>[0-9]+)","text":"status=404 status=200 status=404","unique":"code"}
```

要保留重複值，請將 `unique` 欄改成 `values`。兩者不能並用。使用 `--transform`、`data_pipeline` 或 `transform_tool_result` 時，步驟可用 `regex_values` 或 `regex_unique`，直接輸出 JSON 陣列。

```json
[{"op":"regex_unique","pattern":"status=(?P<code>[0-9]+)","group":"code"}]
```

## 出現次數統計

在「操作」選「出現次數統計」。群組填 `0` 可統計整筆比對，也可輸入捕獲群組編號或名稱。比方說，要從 `status=404 status=200 status=404` 找出常見狀態碼，請使用模式 `status=(?P<code>[0-9]+)`，群組填 `code`。長條圖會列出前十名，按「複製」可取得所有項目的 JSON。

```sh
printf '%s' 'status=404 status=200 status=404' |
  agenticos --regex 'status=(?P<code>[0-9]+)' --frequency code
```

本機 MCP 工具 `regex_test` 的 `request` 使用以下 JSON 字串。CLI 和 MCP 的 `frequencies` 都會列出 `404` 兩次、`200` 一次。

```json
{"pattern":"status=(?P<code>[0-9]+)","text":"status=404 status=200 status=404","frequency":"code"}
```

若要在 `data_pipeline`、`transform_tool_result` 或 `--transform` 統計上一步的文字，使用以下步驟直接取得陣列。

```json
[{"op":"regex_frequency","pattern":"status=(?P<code>[0-9]+)","group":"code"}]
```

統計涵蓋所有頁面，依次數遞減排序，同次數按首次出現順序排列。即使開啟忽略大小寫比對，統計仍依原文區分大小寫。未參與的群組記為 `null`，符合空字串則記為 `""`。比對最多 2,048 筆，統計陣列最多 64 KiB，超限時請縮小輸入範圍。

## 擷取為 JSON

在「操作」選擇「擷取群組為 JSON」，貼上以下兩行文字。

```text
files=007
pages=12
```

使用模式 `(?P<name>[a-z]+)=(?P<value>[0-9]+)`。按「執行」後，按「複製」可取得全部符合的資料，包含其他頁的結果。

```json
[{"name":"files","value":"007"},{"name":"pages","value":"12"}]
```

每筆比對產生一個物件。未命名的群組依編號使用 `$1`、`$2` 等欄名。模式沒有捕獲群組時，`$0` 代表整筆比對。未參與的選用群組為 `null`，有參與但長度為零的群組為空字串。找不到符合項目時回傳空陣列。切回「全部取代預覽」後，原先的取代範本會恢復。

## 終端機與 Agent

```sh
printf '%s\n' files=007 pages=12 | agenticos --regex '(?P<name>[a-z]+)=(?P<value>[0-9]+)' --records
```

MCP 的 `regex_test` 接受下列參數。回傳的 `records` 包含全部物件，`offset` 只影響 `matches` 的分頁。擷取、切分與取代只能選一種。

```json
{"request":"{\"pattern\":\"(?P<name>[a-z]+)=(?P<value>[0-9]+)\",\"text\":\"files=007 pages=12\",\"records\":true}"}
```

## 擷取為 CSV

選擇「擷取群組為 CSV」，執行後按「複製」即可取得所有頁的 CSV。首列依模式中的群組順序列出欄名。未參與的群組和空字串都輸出空欄，沒有符合項目時只輸出欄名。上例的結果如下。

```csv
name,value
files,007
pages,12
```

命令列將 `--records` 換成 `--csv`，或在 MCP 的 `regex_test` 要求中以 `"csv":true` 取代 `"records":true`，即可從 `preview` 取得完整 CSV。欄位保留原文，含逗號、雙引號或換行會自動加上 CSV 引號。匯入試算表時可將欄位指定為文字，保留前導零並避免將內容解讀為公式。

若只需要 CSV 文字，終端機可使用以下流程。MCP 的 `data_pipeline` 也接受相同流程，將輸入文字放在 `text`，把步驟陣列序列化成字串放在 `steps`。

```sh
printf '%s\n' files=007 pages=12 | agenticos --transform '[{"op":"regex_csv","pattern":"(?P<name>[a-z]+)=(?P<value>[0-9]+)"}]'
```

文字最多 32 KiB，模式最多 1,024 位元組，捕獲群組最多 32 個。每頁顯示 40 筆，最多比對 2,048 筆。CSV 與擷取或切分的 JSON 陣列上限為 64 KiB，超過時會提示錯誤，不會截斷資料。

## 切分為 JSON

選擇「切分為 JSON」，用 `[,;]` 切分 `,甲;;乙,` 可得到 `["","甲","","乙",""]`。分隔符號與其中的捕獲群組不會加入結果。沒有符合時，陣列只含原文。MCP 的 `regex_test` 在要求中設定 `split: true`，即可從 `parts` 取得完整結果。

```sh
printf '%s' ',甲;;乙,' | agenticos --regex '[,;]' --split
printf '%s' '甲=1;乙=2' | agenticos --transform '[{"op":"regex_replace","pattern":"=","replacement":":"},{"op":"regex_split","pattern":"[,;]"}]'
```

第二行會先取代再切分，輸出 `["甲:1","乙:2"]`。兩步都能指定 `flags`，也適用於 MCP 的 `data_pipeline`。將 `replacement` 設為空字串可刪除匹配的文字。

## 篩選日誌與原文行號

在「操作」選「保留符合行」，輸入模式 `^ERROR`，把「前後各幾行」設成 1。執行後可看到錯誤行與相鄰的前後文。相鄰範圍重疊的行只列一次。右側列出選取行在原文的行號，從 1 起算，不計額外的前後文。每頁列出 40 行，「複製」會取得完整篩選結果。

勾選「分開設定」後，可分別輸入前文與後文行數。例如前面設 0、後面設 2，會留下錯誤行和接下來的兩行。兩欄都接受 0 至 20。

```sh
printf '%s\n' 'INFO 啟動' 'ERROR 42' 'INFO 重試' 'INFO 完成' |
  agenticos --regex '^ERROR' --lines keep --before-context 0 --after-context 2
```

`--context` 設定兩側的共同值，`--before-context` 和 `--after-context` 各自覆寫對應的一側，與選項順序無關。MCP 的 `regex_test` 請求和資料管線的 `regex_lines` 步驟使用 `before_context`、`after_context`。省略的一側沿用 `context`，未指定時為 0。

選「排除符合行」可去掉符合模式的行，例如以 `^DEBUG` 移除偵錯訊息。這個模式不附帶前後文。兩種模式都逐行比對，不含換行符號，`s` 旗標也不會讓比對跨行。同一行符合多次仍只算一行。空白行可用 `^\s*$` 選取。

勾選「輸出原文行號」或在 CLI 加上 `--line-numbers`，複製結果就能保留原文位置。選取行用冒號分隔，例如 `2:ERROR 42`，前後文用連字號分隔，例如 `3-INFO 重試`。兩種篩選模式都支援，預設關閉。加上行號後的結果最多 64 KiB，超過會回報錯誤。MCP 的 `regex_test` 請求與 `regex_lines` 步驟都可設定 `"line_numbers":true`。

### 終端機與本機 Agent

```sh
printf '%s\n' 'INFO 啟動' 'ERROR 42' 'INFO 重試' 'DEBUG 完成' |
  agenticos --regex '^ERROR' --lines keep --context 1
printf '%s\n' 'INFO 啟動' 'ERROR 42' 'DEBUG 完成' |
  agenticos --transform '[{"op":"regex_lines","pattern":"^ERROR","lines":"keep"},{"op":"regex_records","pattern":"ERROR (?P<code>[0-9]+)"}]'
```

第二個範例會得到 `[{"code":"42"}]`。可在 MCP 的 `data_pipeline` 或 Agent 的 `transform_tool_result` 使用同一組步驟。只需純文字時，使用單一步驟 `regex_lines` 即可。

MCP 工具 `regex_test` 的 `request` 是 JSON 字串，範例如下。

```json
{"pattern":"^ERROR","flags":"i","lines":"keep","context":1,"text":"啟動\nError 42\n重試"}
```

`lines` 可用 `keep` 或 `exclude`，與取代、擷取及切分互斥。`context` 預設 0，保留模式最多可指定前後各 20 行。`count` 是選取行數，`matches` 中的 `line` 是原文行號，`spans[0]` 是整行的 Unicode 純量範圍，不含換行。完整文字放在 `preview`。CLI 和 MCP 會保留原本的 LF、CRLF、CR 及檔尾換行狀態。桌面文字框會將換行統一為 LF。篩行仍受 32 KiB 輸入限制，不受一般模式的 2,048 筆比對上限影響。

## 指定筆次取代

選「指定筆次取代」，以逗號分隔筆次，連續範圍用半形連字號。筆次從 1 開始，依全文比對順序計算。輸入 `2,4-6` 後執行，右側會在第 2、4、5、6 筆加上勾號。未選取的比對以虛線標示。複製會取得全部頁面的完整預覽。取代範本留空可只刪除指定的比對。

```sh
printf '%s' 'A1 A2 A3 A4' | agenticos --regex 'A([0-9])' --replace 'B$1' --only '2,4'
printf '%s' 'A1 A2 A3 A4' | agenticos --transform '[{"op":"regex_replace","pattern":"A([0-9])","replacement":"B$1","only":"2,4"}]'
```

兩者的取代結果都是 `A1 B2 A3 B4`。在 MCP 的 `regex_test` 要求及 `data_pipeline` 的 `regex_replace` 步驟中使用相同的 `only` 字串。範圍重疊只算一次，空白、倒置或超出符合筆數的範圍會報錯。省略 `only` 則全部取代。指定筆次時，`count` 仍為全文比對數，`selected_count` 為選取數，`matches` 的 `selected` 標示各筆是否選取。

## 依範本擷取

在「操作」選「依範本擷取」，可將每筆符合內容重新組合，略過比對範圍外的文字。範本可用 `$0` 表示完整比對、`$2` 表示第二個捕獲群組、`${name}` 表示具名群組、`$$` 表示一個錢號。未參與比對的群組會展開為空字串。

例如將兩筆日誌整理成「狀態碼 路徑」清單。

```sh
printf '%s' 'GET /help 200 | POST /draft 201' |
  agenticos --regex '(?P<path>/[a-z]+) ([0-9]+)' --format '$2 ${path}'
```

`preview` 會包含兩行 `200 /help` 和 `201 /draft`。各筆以換行分隔，保留群組內的換行。切換反白頁面不影響擷取和複製的範圍。範本須為 1 至 512 位元組，結果最多 64 KiB。無符合項目時回傳空字串。

本機 MCP 工具 `regex_test` 的 `request` 可填入以下 JSON 文字。

```json
{"pattern":"(?P<path>/[a-z]+) ([0-9]+)","text":"GET /help 200 | POST /draft 201","format":"$2 ${path}"}
```

用 `--transform`、`data_pipeline` 或 `transform_tool_result` 接續處理時，以下步驟直接輸出純文字。

```json
[{"op":"regex_format","pattern":"(?P<path>/[a-z]+) ([0-9]+)","template":"$2 ${path}"}]
```
