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

## 程序樹記憶體

在 Linux 的「活動監視器」選「程序列表」，開啟瀏覽器或其他應用的根程序詳情。按 Tab 選一個資源分頁再按 Enter，或點選下方的資源按鈕進入分頁。選「程序樹記憶體」，較窄的視窗會顯示「樹狀 PSS」。也可以從「Agent 工作範本」執行「程序樹記憶體」。

- 頂端顯示整棵樹的分攤記憶體（PSS）、常駐量（RSS）、私有常駐量和分攤交換量（SwapPss）。每列的藍線與百分比代表該程序佔已取樣 PSS 的比例。深度 0 是根程序。
- 有讀取缺漏時會標示「部分資料小計」。請先核對取樣數、可見數和索引缺漏。沒有讀值時顯示「—」。排行外的程序仍計入小計。
- 按重新整理或 F5 取得新快照。複製按鈕或 Ctrl+C 可複製含原始 KiB 數值、父 PID 和啟動刻度的報表。切離分頁就會停止未完成的查詢，釋放排行資料。程序清單的例行更新不會重讀整棵樹的映射。
- 分頁需要 Linux 程序資源介面及可用的記憶體映射。Mac App 內建的模擬程序目錄不提供這些資料，會隱藏這一頁。

範圍包含根程序及可見後代，排除本次查詢啟動的取樣器。已改由其他父程序管理的工作、外部共用服務和 GPU 顯存不在統計範圍內。

在 Linux 終端機可用以下方式讀取同一份報告。範例使用目前的 shell，實際檢查 Chrome 或 WebView 時請換成目標程序的 PID。

~~~sh
pid=$$
agenticos-monitor process-tree-memory "$pid"
agenticos-monitor process-tree-memory "$pid" --json
args=$(printf '{"pid":"%s"}' "$pid")
agenticos --local-tool process_tree_memory "$args"
agenticos --local-tool --run-prompt process-tree-memory "$args"
~~~

若已取得啟動刻度，可用 `agenticos-monitor process-tree-memory "$pid" "$start_ticks" --json` 指定根程序身分。請把 `start_ticks` 設成先前報表的同名欄位。PID 被重用時會拒絕取樣，避免把新程序當成舊程序比較。活動監視器自動執行這項核對。

本機 MCP 用戶端可用 `tools/call` 直接呼叫 `process_tree_memory`，參數為 `{"pid":"123"}`。結果在 `structuredContent`。比較兩次結果前請核對 `pid`、`start_ticks` 和 `complete`。系統維持個別程序查詢的權限設定，未開放該工具的連線也不會列出範本。

### 解讀結果

- `pss_kib` 為分攤後的常駐用量。`rss_kib` 為程序常駐量加總，可能多次計入同一個共用頁。`private_kib` 為私有常駐頁，`swap_pss_kib` 為分攤後的交換用量。四項都以 KiB 為單位，請勿將這些數字相加。優先使用核心的 `smaps_rollup`，缺少該檔時才逐段彙總 `smaps`。[Linux 核心的 /proc 說明](https://docs.kernel.org/filesystems/proc.html)
- `top` 僅列 PSS 最高的 12 個程序，同值按 PID 由小到大。`depth` 從根的 0 算起。總計涵蓋所有成功取樣的程序。`other_count` 和 `other_pss_kib` 分別是已取樣但未進入排行的程序數和 PSS 小計。沒有任何有效樣本時，`other_pss_kib` 為 `null`。此快照會依序讀取程序，執行期間頁面仍可能變動。
- `visible` 是索引中從根可抵達的程序數。按父子關係深度優先，最多讀取 256 個程序的映射，其餘計入 `limited`。`sampled` 記錄同時取得 RSS 和 PSS 的程序數。沒有成功樣本時總計為 `null`。若部分樣本缺少私有頁或交換欄位，對應的小計也為 `null`。
- `discovery` 記錄建立全機父子關係索引時的缺漏，所屬可能未知。`skipped` 只計可見樹內取樣失敗的筆數。兩者都區分 `vanished`、`unreadable` 與 `changed`。只要有缺漏或未取樣的程序，`complete` 就是 `false`。根程序結束或身分變更時，整次查詢失敗。

`tests/process_tree_memory_smoke.py` 在 Linux 建立三代程序，比對核心讀值、CLI、一般與按需 MCP。另設無讀取權限的程序，確認部分取樣和完全無資料能分開呈現。
