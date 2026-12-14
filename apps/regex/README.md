# 正規表示式測試

在「開發工具」開啟「正規表示式測試」。輸入模式和文字後，按「執行」或 Ctrl／⌘ + Enter。點開單筆結果可查看群組與反白位置。原文會保留在視窗中。

## 擷取為 JSON

勾選「擷取群組為 JSON」，貼上以下兩行文字。

```text
files=007
pages=12
```

使用模式 `(?P<name>[a-z]+)=(?P<value>[0-9]+)`。按「執行」後，按「複製」可取得全部符合的資料，包含其他頁的結果。

```json
[{"name":"files","value":"007"},{"name":"pages","value":"12"}]
```

每筆比對產生一個物件。未命名的群組依編號使用 `$1`、`$2` 等欄名。模式沒有捕獲群組時，`$0` 代表整筆比對。未參與的選用群組為 `null`，有參與但長度為零的群組為空字串。找不到符合項目時回傳空陣列。取消勾選後，原先的取代範本會恢復。

## 終端機與 Agent

```sh
printf '%s\n' files=007 pages=12 | agenticos --regex '(?P<name>[a-z]+)=(?P<value>[0-9]+)' --records
```

MCP 的 `regex_test` 接受下列參數。回傳的 `records` 包含全部物件，`offset` 只影響 `matches` 的分頁。擷取與取代不能同時使用。

```json
{"request":"{\"pattern\":\"(?P<name>[a-z]+)=(?P<value>[0-9]+)\",\"text\":\"files=007 pages=12\",\"records\":true}"}
```

要直接轉成 CSV，可在終端機使用以下流程。MCP 的 `data_pipeline` 也接受相同流程，將輸入文字放在 `text`，把步驟陣列序列化成字串放在 `steps`。

```sh
printf '%s\n' files=007 pages=12 | agenticos --transform '[{"op":"regex_records","pattern":"(?P<name>[a-z]+)=(?P<value>[0-9]+)"},{"op":"table","from":"records","to":"csv","action":"convert"}]'
```

文字最多 32 KiB，模式最多 1,024 位元組，捕獲群組最多 32 個。每頁顯示 40 筆，最多比對 2,048 筆。擷取的 JSON 陣列上限為 64 KiB，超過時會提示錯誤，不會截斷資料。
