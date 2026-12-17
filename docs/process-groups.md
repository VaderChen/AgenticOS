# 追蹤同一組工作程序

活動監視器的程序搜尋、CLI 和本機工具共用下列查詢方式。先查詢目標 PID，在程序概覽或 CLI 結果讀取 PGID 和 SID。

| 條件 | 範圍 |
| --- | --- |
| `pid:123,456` | 同時追蹤 PID 123 和 456 |
| `ppid:123` | 父程序為 123 的直接子程序 |
| `pgid:123` | 程序群組 123，例如同一條管線中的工作 |
| `sid:123` | Linux 工作階段 123，可包含多個程序群組 |

四種條件皆可用半形逗號連接最多 16 個同類識別碼，中間不要加空格。只要符合其中一個就會列出，每個程序只列一次。例如 `uid:1000 threads>=2 pgid:123,456` 會找出兩組工作中屬於該使用者且至少有兩條執行緒的程序。清單僅用於搜尋，停止或結束程序仍須逐一選取。

可在識別碼前加入使用者與資源條件。例如在活動監視器搜尋 `uid:1000 rss>=128MiB sid:123`。識別碼依本機取樣結果替換，已自行建立新工作階段的程序需另查。

```sh
agenticos-monitor processes --state all --search 'pid:123' --json
agenticos-monitor processes --state all --search 'pgid:123'
agenticos --local-tool process_search '{"query":"threads>=1 sid:123","filter":"all","cursor":"0"}'
```

MCP 的 `process_search` 使用相同參數。無法取得核心資料時省略 `pgid`、`sid`，這類程序不會符合群組或工作階段查詢。查詢僅供檢視，不會對整組程序送出訊號。
