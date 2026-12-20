# 排程預覽

在「應用程式」的開發工具中開啟「排程預覽」，選擇常用規則或貼上五欄 cron 運算式，設定基準時間、方向和筆數後按「預覽」。基準時間本身不列入結果。選「往前」會先列出最近一次符合規則的時刻。用「下一頁」繼續往所選方向查詢，「上一頁」回看先前的結果。「複製清單」會把本頁每筆時間放在獨立一行，可直接貼到試算表。這項工具只計算時間，不會建立、修改或執行排程。

## 命令列及 Agent

下列操作會取得 2026 年 12 月 18 日星期五上午 9 點之後的三個平日上午 9 點，依序是 12 月 21、22、23 日。

```sh
agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-18T09:00 3
agenticos --find-tools 'app:排程預覽' --json
agenticos --local-tool cron_preview '{"expression":"0 9 * * MON-FRI","after":"2026-12-18T09:00","count":"3"}'
```

MCP 的 `cron_preview` 接受相同的三個字串參數。直接使用 `--cron-preview` 可省略筆數，預設為 8 筆。每次查詢最多列出 32 筆。`count` 正數往後推算，負數往前推算，不能為零。`runs` 依距離基準時間由近至遠排列。如果指定的日期無法成立或結果超出西元 0001 至 9999 年，`complete` 為假。結果使用輸入的鐘面時間，不套用時區轉換或夏令時間修正。

## 比對兩條排程

想知道平日上午九點的備份和每月一日上午九點的月報何時同時啟動，可在「常用排程」選「週一至週五早上 9 點」，再於「比對排程」填入 `0 9 1 * *`。按「預覽」後，清單只列出每月一日恰逢平日的上午九點。清空比對欄即可回到單條排程。

```sh
agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-18T09:00 5 --with '0 9 1 * *'
agenticos --local-tool cron_overlap '{"expression":"0 9 * * MON-FRI","other":"0 9 1 * *","after":"2026-12-18T09:00","count":"5"}'
agenticos --mcp --allow cron_overlap
```

這組查詢會列出 2027 年 1、2、3、4、6 月的第一天。5 月 1 日是週六，因此略過。改用負筆數可回查較早的共同時刻。MCP 工具 `cron_overlap` 接受與本機工具相同的四個字串。回傳的 `day_match` 與 `other_day_match` 分別描述兩條規則內部的日期和星期如何組合，兩條規則都成立才會列入 `runs`。

比對前請確認兩條規則使用同一時區。預設的「同一分鐘啟動」只看啟動時刻。兩種比對方式都不讀取實際工作紀錄。

## 比對執行期間

填入第二條規則後，將「比對方式」切換成「執行期間重疊」，分別輸入預估執行分鐘數，每項可填 1 至 1440 的整數。下例中，第一項週五 23:50 啟動，執行 30 分鐘。第二項週六 00:05 啟動，執行 20 分鐘。兩者在週六 00:05 至 00:20 重疊 15 分鐘。

```sh
agenticos --cron-preview '50 23 * * FRI' 2026-12-19T00:00 1 --with '5 0 * * SAT' --minutes 30 20
agenticos --local-tool cron_windows '{"expression":"50 23 * * FRI","other":"5 0 * * SAT","after":"2026-12-19T00:00","count":"1","minutes":"30","other_minutes":"20"}'
agenticos --mcp --allow cron_windows
```

MCP 和本機工具共用上例的六個字串參數。每當一項啟動時另一項也在執行，就列出一筆。兩項同時啟動只列一次，結束和啟動恰好相接不計。若一項在上次執行結束前又啟動，取各自最近一次啟動計算該筆重疊時間。相鄰結果可能涵蓋相同分鐘，請勿直接加總。

`runs` 列出重疊起點，依此起點套用查詢方向並排除基準時刻。個別工作可能在基準之前就已啟動。`conflicts` 依相同順序列出第一項（A）的啟動時間 `first`、第二項（B）的啟動時間 `second` 和 `overlap_minutes`。按「複製清單」可將重疊起點、A 啟動時間、B 啟動時間、重疊分鐘數這四欄貼到試算表。

## 往前推算

以下指令會列出 12 月 17、16、15 日的上午 9 點。保留既有欄位名稱 `after` 作為雙向查詢的基準時間。繼續往前查時，將上一批最後一個時刻填入 `after`，維持負筆數即可。結果只依運算式推算，實際執行狀態須另查工作日誌。

```sh
agenticos --cron-preview '0 9 * * MON-FRI' 2026-12-18T09:00 -3
agenticos --local-tool cron_preview '{"expression":"0 9 * * MON-FRI","after":"2026-12-18T09:00","count":"-3"}'
```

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
