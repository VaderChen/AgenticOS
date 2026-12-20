# 跨時區排程

在應用程式庫的「生產力」開啟「跨時區排程」。先按「現在」或填入 UTC 搜尋起點，設定搜尋天數與會議分鐘數。依每位成員所在城市填寫當地工作時間，點星期按鈕切換工作日，再按「找共同時段」。工具只比對輸入的班表，不讀取行事曆或發送邀請。

## 從排程建立投票

按「載入範例」會以台北、倫敦和東京三地示範。第一場從 2026 年 3 月 9 日 UTC 08:30 開始。台北當地為 16:30、倫敦 08:30、東京 17:30。三地共重疊 150 分鐘，安排 45 分鐘的會議最晚要在 UTC 10:15 開始。

- 點選候選時段，或用方向鍵切換，就能查看當地日期、起訖時間及 UTC 時差。「複製本場」包含這些資料。
- 「複製時段」每行列出本頁的一場會議，時間均為 UTC。「複製請求」會包含班表與姓名，適合交給本機 Agent 重算。
- 按「複製投票範本」，開啟[時段投票](../meeting-poll/README.md)，展開「貼上投票 JSON」並匯入。每人每場預設未回覆，投票範本只包含本頁時段、姓名和回覆欄。切換到其他頁可建立另一份投票。

## 命令列

```sh
agenticos --meeting-windows - <<'JSON'
{"at":"2026-03-09T00:00:00Z","minutes":45,"days":7,"people":[{"name":"小安","zone":"台北","hours":"09:00-12:00,13:00-19:00"},{"name":"Sam","zone":"Europe/London","hours":"08:30-17:30"},{"name":"葵","zone":"東京","hours":"10:00-20:00"}]}
JSON
```

| 欄位 | 用法 |
| --- | --- |
| `at` | 起點須含時差或 Z。有秒或小數且未滿整分鐘時，向上取到下一分鐘 |
| `days` | 搜尋 1 至 14 天，預設 7。每一天固定 24 小時 |
| `minutes` | 會議長度 1 至 1440 分鐘，須完整落在搜尋範圍內 |
| `people` | 1 至 12 位成員。每人必填不重複的 `name` 和城市或 IANA 時區 `zone`。可多人共用同一時區 |
| `people[].weekdays` | 字串，1 到 7 代表週一到週日，各日不可重複。預設 `"12345"` |
| `people[].hours` | 預設 `"09:00-18:00"`。用逗號分隔最多 4 個時段。開始時間含在內，結束時間不含。全天填 `00:00-24:00` |
| `limit`、`offset` | 每頁 1 至 12 筆，預設 6。起始索引從 0 算起，用回覆中的 `next_offset` 續查，值為 null 時已到最後一頁 |

跨夜班按開始日計算。例如 `"weekdays":"5","hours":"22:00-02:00"` 會包含週六凌晨。相鄰和重疊時段會合併。時差按當時的時區資料換算，夏令時間跳過的鐘點不會產生候選。回撥後再次出現的當地時間可能產生兩個不同的 UTC 候選，請用 `start` 和 `end` 辨識。

每個連續交集只列最早一場。`items` 中的 `start` 與 `end` 是會議起訖，`latest_start` 是最晚可開始的時間，`until` 是交集結束時間，以上均用 UTC。`available_minutes` 是整段交集的長度。`local` 按 `people` 順序列出各成員當地起訖與時差。`total` 是所有符合長度的交集數量，沒有交集時為 0。

## 本機 MCP 與 Agent

以 `agenticos --mcp --allow meeting_windows,meeting_poll` 啟動本機服務。可用 `agenticos --find-tools "app:office.meeting-windows" --json` 查詢。以下為 `tools/call` 的參數，`request` 是不超過 64 KiB 的 JSON 字串。

```json
{"name":"meeting_windows","arguments":{"request":"{\"at\":\"2026-11-01T00:00:00Z\",\"days\":1,\"minutes\":30,\"people\":[{\"name\":\"Sam\",\"zone\":\"America/New_York\",\"weekdays\":\"7\",\"hours\":\"01:15-01:45\"}]}"}}
```

此例會得到兩場不同的 01:15，分別是 UTC 05:15 與 06:15。可把 `structuredContent.slots` 交給 `meeting_poll`，每人的 `votes` 順序和長度必須與該頁時段一致。只在確定輸入與原投票相同時重用回覆。參見[流程預檢](../../docs/mcp-preflight.md#只檢查流程)與[整合測試](../../tests/meeting_windows_smoke.py)。

若只要查各城市週一至週五 09:00 至 18:00 的第一個共同時段，可直接使用[世界時鐘](../local-tools/README.md)的 `find_meeting_time`。
