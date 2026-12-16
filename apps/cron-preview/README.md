# 排程預覽

在「應用程式」的開發工具中開啟「排程預覽」，選擇常用規則或貼上五欄 cron 運算式，設定起點和筆數後按「預覽」。起點本身不列入結果。「複製清單」會把每筆時間放在獨立一行，可直接貼到試算表。這項工具只計算時間，不會建立、修改或執行排程。

## 命令列及 Agent

下列操作會取得 2026 年 12 月 18 日星期五上午 9 點之後的三個平日上午 9 點，依序是 12 月 21、22、23 日。

```sh
agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-18T09:00 3
agenticos --find-tools 'app:排程預覽' --json
agenticos --local-tool cron_preview '{"expression":"0 9 * * MON-FRI","after":"2026-12-18T09:00","count":"3"}'
```

MCP 的 `cron_preview` 接受相同的三個字串參數。直接使用 `--cron-preview` 可省略筆數，預設為 8 筆。兩種入口都最多列出 32 筆。`runs` 依時間排序。如果指定的日期無法成立或結果超過西元 9999 年，`complete` 為假。結果使用輸入的鐘面時間，不套用時區轉換或夏令時間修正。

## 規則

依序填入分鐘、小時、日期、月份、星期。可用星號、逗號清單、遞增範圍與間隔。月份與星期可用三個英文字母，星期日用 0 或 7。日期與星期都以具體值開頭時，符合任一項就列出，同一天只列一次。若其中一欄以星號開頭，兩欄都要符合。詳見 [crontab 的欄位定義](https://man7.org/linux/man-pages/man5/crontab.5.html)與 [Cronie 的日期判斷](https://github.com/cronie-crond/cronie/blob/master/src/cron.c)。

| 運算式 | 顯示時刻 |
| --- | --- |
| `*/15 9-17 * * MON-FRI` | 週一至週五 09:00 到 17:45，每 15 分鐘一次 |
| `30 8 1 * MON` | 每月 1 日或每週一的 08:30 |
| `0 0 29 FEB *` | 閏年 2 月 29 日午夜 |

亦支援 `@hourly`、`@daily`、`@midnight`、`@weekly`、`@monthly`、`@yearly` 與 `@annually`。請勿附上帳號、命令或秒數欄。

## 系統監視器

Linux 的排程工作詳情、`agenticos-monitor scheduled-tasks --json` 和本機工具 `scheduled_tasks` 共用預估欄位 `estimated_next_local`。預估只查詢未來八年內的第一筆。遇到檔案已指定 `TZ` 或 `CRON_TZ`、開機觸發或無法判讀的規則時，會省略此欄。實際觸發時刻仍取決於裝置的排程服務。systemd 計時器沿用服務提供的觸發資訊。
