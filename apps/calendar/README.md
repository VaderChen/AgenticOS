# 日曆找空檔

在日曆按「找空檔」，設定日期、每日時段和所需分鐘數。選取結果後，日曆會預填行程時間。輸入標題並按「儲存」才會新增行程。若期間日曆已變更，請重新搜尋，避免使用過期的空檔。

查詢使用本機日期及時間，涵蓋所有分類。只填 `from` 就會搜尋當天 09:00 至 18:00 之間至少 30 分鐘的空檔。可用 `to` 指定最後一天，含首尾最多 31 天。全天行程預設占用整天，可設 `ignore_all_day` 為 `true` 略過。沒有結束時間的定時行程預設占用 30 分鐘，可用 `point_minutes` 調整。

## CLI 和本機 MCP

以下範例搜尋兩天內可安排 45 分鐘會議的時段。

```sh
echo '{"op":"calendar_availability","from":"2028-02-29","to":"2028-03-01","minutes":45}' | agenticos --calendar
```

MCP 工具 `calendar_availability` 的 `request` 參數是 JSON 字串。也可以在終端機直接呼叫同一工具。

```sh
agenticos --local-tool calendar_availability '{"request":"{\"from\":\"2028-02-29\",\"to\":\"2028-03-01\",\"minutes\":45}"}'
```

每個 `slots` 項目列出日期、開始時間、整段空檔的終點與長度。若 `time` 為 10:15、`end` 為 12:00，則 `minutes` 為 105。安排 45 分鐘時請用 `suggested_end` 的 11:00 作為行程結束時間。

查詢不回傳行程標題。每頁最多 12 筆。若 `next_offset` 有值，保留原條件與回傳的 `revision`，用該值作為 `offset` 續查。只有在使用者要求新增時才呼叫 `calendar_create`，並帶入相同的 `revision`。若版本已變更，請重新查詢並確認時段。
