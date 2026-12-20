# 訂閱行事曆

在 AgenticOS 的應用程式庫搜尋「訂閱行事曆」，安裝後開啟。Mac 也可以在「本機工具」的「日常試算」選取「訂閱行事曆」。此工具只計算扣款排程，不連接付款服務、不修改實際訂閱，也不會寫入系統行事曆。

## 查看每月扣款

1. 輸入要查看的年度。桌面視窗提供三筆可修改的範例，每次可試算同一幣別的 1 至 24 筆訂閱。
2. 填寫名稱、每次扣款金額、週期和首次扣款日。有結束日期時可填「截止日」，當天仍計入。
3. 按「更新試算」，選月份查看小計和逐筆明細。按「全年」可切回該年所有扣款。Mac 原生表單也可選「扣款月份」並按「執行」。
4. 桌面視窗不會自動保存輸入。要留存清單，請按「複製設定」，自行將 JSON 存在本機。下次展開「匯入與保存」，貼上 JSON 後按「載入並取代」。資料通過檢查後才會取代原清單。

週繳每 7 天一次。月繳、季繳、年繳從首次扣款日起每 1、3、12 個月扣款。當月沒有相同日期時取月底，下一次仍按原始日期計算。例如 2028 年 1 月 31 日開始的月繳項目，接下來是 2 月 29 日、3 月 31 日、4 月 30 日。每筆金額固定，不套用匯率、稅率或商家的假日調整規則。

## CLI 與 Agent

```sh
agenticos --subscriptions '{"year":2028,"month":2,"items":[{"name":"月繳","amount":"0.10","start":"2028-01-31","through":"2028-03-31","cycle":"monthly"},{"name":"年繳","amount":"0.20","start":"2024-02-29","cycle":"yearly"}]}'
agenticos --find-tools app:utilities.subscriptions
```

範例的 2 月 29 日有兩筆扣款，當月合計 `0.30`，全年合計 `0.50`。也可用 `agenticos --subscriptions -` 從標準輸入讀取最多 64 KiB 的 JSON。

本機 MCP 工具 `subscription_calendar` 和 `agenticos --local-tool subscription_calendar` 都接受 `request` 字串，內容和 CLI 的 JSON 相同。下列參數可供 Agent 直接套用。

```json
{"request":"{\"year\":2028,\"items\":[{\"name\":\"雲端空間\",\"amount\":\"90.00\",\"start\":\"2028-01-31\",\"cycle\":\"monthly\"}]}"}
```

| 欄位 | 說明 |
| --- | --- |
| `year` | 公曆年，1 至 9999 的整數 |
| `items` | 每筆含 `name`、`amount`、`cycle`、`start`，可另加 `through` |
| `name` | 去除首尾空白後 1 至 48 字，不含控制字元。相同名稱仍分筆計算 |
| `amount` | 大於零的字串，最多九位整數、兩位小數 |
| `cycle` | `weekly`、`monthly`、`quarterly` 或 `yearly` |
| `start`、`through` | 日期用 `YYYY-MM-DD`，截止日不可早於首次扣款 |
| `month` | 選填 1 至 12 的整數。省略時查全年 |
| `offset`、`limit` | 從第 0 筆開始，每頁預設 20 筆，可指定 1 至 50 筆 |

`annual_total` 和 `months` 永遠涵蓋全年，`subtotal` 和 `groups` 分別是選取期間的金額和扣款筆數。明細 `items` 依日期排序，同日按輸入順序排列，`row` 從 1 起算。續查時將 `next_offset` 填入 `offset`，直到回傳 `null`。分頁不會改變合計。桌面視窗的「載入並取代」只讀取清單設定 `year` 和 `items`，不接受查詢用的月份及分頁欄位。
