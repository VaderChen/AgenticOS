# 加權平均

從「生產力」開啟「加權平均」。輸入項目名稱、權重和分數，或展開「貼上試算表」貼入以 Tab 分隔的資料。每列一項，可直接貼回本工具四種語言的完整表格，也可只貼前三欄。按「取代清單」才會更換資料。匯入失敗會保留現有項目。

權重可使用學分、配分或比例，不必合計為 100。分數空白表示待評，零分則納入平均。輸入 1 至 100 項，權重介於 0.01 至 10000，分數和目標介於 0 至 100，最多兩位小數。

- 目前平均只計算已評項目。全數待評時顯示「—」。
- 總分範圍分別以待評項目全得 0 分或 100 分計算。貢獻分數是該項分數乘以其占全部權重的比例。
- 達標與否以未捨入的總分判斷。仍可達標時，待評項目所需的加權平均向上取至小數第二位。
- 「複製表格」會附上欄名和貢獻分數。重新匯入四欄時請保留欄名。工具會重新計算貢獻分數。目標及試算值保留目前設定。

## 預估總分

展開「預估總分」，以逗號分隔最多 10 組待評項目的加權平均。每組會顯示預估總分，填寫目標時也會顯示是否達標。試算不會更改已評分數或填入待評欄位。全部項目已評分時停用試算。

下例已評項目占四成、得零分。剩下六成若得 83.33 分或 83.34 分，總分顯示都為 50.00，只有後者達到 50 分。

```sh
agenticos --weighted-average '{"items":[{"name":"A","weight":"2","score":"0"},{"name":"B","weight":"3"}],"target":"50","scenarios":["83.33","83.34"]}'
```

CLI 和 MCP 使用相同的 `scenarios` 字串陣列。回傳順序與輸入一致，包含待評平均 `pending_average`、預估總分 `final_average` 及達標結果 `meets_target`。未設目標時達標結果為 `null`。

## CLI

下例中，作業 90 分占兩成，期中考 76 分占三成。若要達到 80 分，占五成的期末考至少要 78.40 分。

```sh
agenticos --weighted-average '{"items":[{"name":"作業","weight":"20","score":"90"},{"name":"期中考","weight":"30","score":"76"},{"name":"期末考","weight":"50"}],"target":"80"}'
printf '作業\t20\t90\n期中考\t30\t76\n期末考\t50\n' | agenticos --weighted-average -
```

CLI 和 MCP 上限為 16 KiB。JSON 的數值使用字串，待評項目可省略 score。未填目標時 status 和 required_average 為 null。設定目標後，status 會回傳 secured（已確保達標）、pending（仍可達標）或 unreachable（無法達標）。只有 pending 會給出 required_average。

## Agent 與 MCP

工具名稱為 `weighted_average`，參數 `request` 使用上述 JSON 或試算表文字。「試算達標分數」範本使用 `score-target`，展開範本不會執行工具。

```sh
agenticos --local-tool weighted_average '{"request":"作業\t20\t90\n期中考\t30\t76\n期末考\t50"}'
agenticos --local-tool --prompt score-target '{"items":"[{\"name\":\"平時\",\"weight\":\"2\",\"score\":\"0\"},{\"name\":\"期末\",\"weight\":\"3\"}]","target":"50"}'
```
