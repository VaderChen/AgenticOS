# 紀念日與倒數

在「應用程式」的「生產力」開啟「紀念日與倒數」（`office.occasions`）。程式採用本機日曆，提供繁體中文、英文、日文、韓文介面。

## 記下重要的日子

1. 按「新增日期」或 Ctrl／⌘ + N，輸入名稱、類型和原始日期。選擇「單次倒數」記錄旅行或活動。生日和週年紀念會每年計算下一次日期，並在清單列出屆時的歲數或週年數。若原始日期在未來，會從那天開始。
2. 2 月 29 日的生日和週年紀念可指定平年採 2 月 28 日、3 月 1 日，或只在閏年顯示。閏年仍按 2 月 29 日計算。原始日期會一直保留。
3. 「全部」先列今天和即將到來的日子，再從最近過去的單次日期往回排。「未來 30 天」從明天開始。小日曆顯示今天起 31 天，按有標記的日期篩選，再按一次取消。窄視窗和觸控裝置可用「指定日期」選擇，按「全部」解除篩選。僅比對清單上的當次日期。
4. 點開一列可查看備註和從原始日期至今的天數、編輯或刪除。計算相隔天數時，當天算 0 天。「複製本頁」提供可貼到試算表的文字，名稱前會加單引號，包含類型、當次日期及剩餘天數，省略備註。Ctrl／⌘ + F 可搜尋名稱和備註，按 Enter 查詢。
5. 每筆資料預設不分享。勾選「顯示在今日總覽」後，總覽工具可讀取該筆識別碼、名稱和期間內的當次日期。取消勾選後重新整理總覽即可移除。總覽不另存資料，也不發送通知。

本機日期以執行環境為準，跨日、切換時區或由其他工具修改資料後可按「重新整理」。日期以西曆 YYYY-MM-DD 保存，時區變更不會改寫日期。Mac 主機和隔離的桌面可能使用不同的帳號、資料目錄和時區。

## 本機 CLI 與 MCP

下例先查詢版本，再用 `jq` 組合新增要求。執行第二行會寫入一筆資料。

```sh
book=$(printf '%s\n' '{"op":"occasion_query"}' | agenticos --occasions)
printf '%s\n' "$book" | jq '{op:"occasion_create",revision,item:{name:"書店開幕",date:"2020-02-29",kind:"anniversary",leap:"mar1"}}' | agenticos --occasions
```

查詢本機工具或開啟唯讀服務可分別使用下列指令。

```sh
agenticos --find-tools 'app:紀念日與倒數' --json
agenticos --local-tool occasion_query '{"request":"{\"view\":\"soon\"}"}'
agenticos --mcp --allow occasion_query
```

直接使用 `--occasions` 時，從標準輸入提供含 `op` 的 JSON 物件。MCP 及 `--local-tool` 用下表的工具名選擇操作，將其餘欄位序列化成 `request` 字串，不可在內部指定 `op`。讀取 `occasion_query` 可取得所有紀念日及私人備註，只想分享已勾選的摘要可改用 `daybook_query` 的 `source=occasions`。後者也有權讀取總覽的其他來源。

| 工具 | 欄位 |
| --- | --- |
| `occasion_query` | 全部選填。`view` 可用 `all`（預設）、`today`、`soon` 或 `past`。`kind` 限制類型，`text` 搜尋名稱和備註。`all` 可傳 `on` 篩選當次日期。`anchor_id` 可定位資料所在頁。 |
| `occasion_create` | 傳 `revision` 和 `item`。必填 `name` 和 `date`。`kind` 可用 `once`（預設）、`birthday` 或 `anniversary`。`leap` 可用 `feb28`（預設）、`mar1` 或 `skip`。選填 `note` 和 `daybook`（預設 false）。 |
| `occasion_update` | 傳 `revision`、`id` 和 `item`，只需傳要修改的欄位。將 `note` 設為空字串可清除備註。 |
| `occasion_delete` | 傳 `revision` 與 `id`，永久刪除一筆。 |

`occurrence` 是當次日期，`days` 為剩餘天數，已過的單次事件會是負數。`elapsed_days` 從原始日期算至今天，未到時為空值。`years` 是當次的週年數或年齡，單次事件為空值。`counts` 套用名稱及類型篩選，涵蓋全部檢視。傳入 `calendar:true` 可取得今天的星期 `weekday`（週一為 1）和 31 天各日筆數。

每頁七筆。續頁沿用原條件、`revision` 和 `today`，傳 `offset=next_offset`。寫入時使用最新的 `revision`。若收到 `occasions_changed` 或無法確認操作結果，先重新查詢核對，避免重複寫入。

同一桌面帳號共用 `$XDG_DATA_HOME/agenticos/occasions.json`，未指定絕對路徑時使用 `~/.local/share/agenticos/occasions.json`。儲存使用檔案鎖和原子替換。最多 2,048 筆，名稱和搜尋文字上限 160 個 UTF-8 位元組，單行備註最多 480 個位元組。完整要求上限 4,096 個位元組。
