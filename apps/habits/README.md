# 習慣追蹤

在「應用程式」的「生產力」開啟「習慣追蹤」（`office.habits`）。按「新增習慣」或 Ctrl／⌘ + N，輸入名稱和開始日期，勾選要重複的星期。日期預設為今天，想補登可選較早的日期。

- 每週從週一開始。點空格打卡，再點一次取消。實心勾號代表已完成，圓點是未排定日，虛線代表尚未到期。可以用 Tab 移動焦點，再按空白鍵操作。
- 箭頭可翻週。「本週」回到今天。左側進度依今天和搜尋文字統計，查看以前的週表也不會改變。Ctrl／⌘ + F 搜尋習慣，按 Enter 執行。清空搜尋欄即可恢復。複製週表只複製目前頁面，名稱會加上單引號以便貼入試算表。
- 連續次數依排定日計算，跳過休息日和暫停期間。今天仍可打卡，直到明天才會因漏掉今天而中斷。補登或取消會更新連續和最佳次數。
- 按鉛筆編輯名稱、星期、分享或暫停。取消勾選「暫停這個習慣」即可恢復。排程變更從今天起生效，如果今天已完成，從明天起生效。過去的排程和紀錄會保留。刪除會移除整筆習慣和全部打卡。
- 預設只有習慣追蹤工具可讀取。勾選「顯示在今日總覽」後，總覽可讀取期間內今天起有排定且未完成的習慣名稱、日期和識別碼。取消勾選後重新整理總覽即可移除。總覽不會列出習慣的連續次數和歷史紀錄。

## 本機命令

`agenticos --habits` 從標準輸入接收一個 JSON 物件。以下指令先查詢，再使用版本新增每週一、三、五閱讀的習慣。需要 `jq` 取出版本和組合參數。

```sh
book=$(printf '%s\n' '{"op":"habit_query"}' | agenticos --habits)
jq '{op:"habit_create",revision,item:{name:"閱讀",weekdays:[1,3,5]}}' <<EOF | agenticos --habits
$book
EOF
```

| 操作 | 可用欄位 |
| --- | --- |
| `habit_query` | `view` 可選 `active`（預設）、`paused`、`today`、`all`。`week` 填該週任一天，`text` 依名稱搜尋，`anchor_id` 尋找項目所在頁 |
| `habit_create` | 填 `revision` 和 `item`。必填 `name`，可加 `start`、`weekdays`（週一至週日為 1 到 7，預設每天）、`daybook`（預設 false）和 `paused` |
| `habit_mark` | 填 `revision`、`id`、`date` 及 `done`。true 記錄完成，false 取消。只接受已排定且不晚於今天的日期 |
| `habit_update` | 填 `revision`、`id` 與 `item`。只指定要修改的 `name`、`weekdays`、`daybook` 或 `paused` |
| `habit_delete` | 填 `revision` 和 `id`。永久刪除一筆習慣 |

日期用本機日曆的 YYYY-MM-DD。回傳 `week` 為該週週一，`days` 依週一至週日列出 `done` 已完成、`due` 今日待完成、`missed` 可補登、`future` 尚未到期、`off` 未排定。`streak` 和 `best` 以今天為基準，`effective` 為最新排程生效日。每頁六筆，續頁沿用查詢條件、`today`、`revision` 和 `offset=next_offset`。若收到 `habits_changed` 或未收到成功回覆，請重新查詢並核對，避免重複寫入。

## MCP 和資料

以 `agenticos --find-tools 'app:習慣追蹤' --json` 查詢。上述五種操作也是同名 MCP 工具。工具參數 `request` 是 JSON 字串，省略 `op`。只需讀取時，啟動 `agenticos --mcp --allow habit_query`。工具使用例子如下。

```sh
agenticos --local-tool habit_query '{"request":"{\"view\":\"today\"}"}'
```

同一帳號的桌面與命令列共用 `$XDG_DATA_HOME/agenticos/habits.json`，未設定時使用 `~/.local/share/agenticos/habits.json`。資料以檔案鎖與版本檢查保護，寫完才原子替換。最多 512 筆習慣，打卡和排程異動合計最多 100,000 筆。名稱最多 160 個 UTF-8 位元組，單次要求最多 4096 位元組。
