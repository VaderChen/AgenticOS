# Agent 工作範本

到「應用程式庫」的「開發」分類開啟「Agent 工作範本」。搜尋中文標題、範本 ID 或工具名稱，選取範本後即可查看會用到的工具和順序。清單依平台、可用工具及本次呼叫的允許與排除設定產生。任一步驟不可用，整個範本就不會列出。

## 樞紐分析與總計

選擇 `pivot-review`，按「套用範例」再預檢及執行。範本只呼叫本機 `table_query`。將含欄名的原始資料放入 `text`，格式填入 `from`。在 `query` 字串中指定列鍵 `group_by`、單一類別欄 `pivot` 及要統計的欄號。欄號從 1 開始。

```sh
agenticos --local-tool --run-prompt pivot-review - --allow table_query <<'JSON'
{"from":"csv","text":"門市,月份,收入\n北,一月,80\n北,一月,40\n北,二月,60\n南,一月,30","query":"{\"group_by\":[1],\"pivot\":[2],\"sum\":[3],\"avg\":[3]}"}
JSON
```

輸出 `results[0].result.text` 是二維 JSON 陣列的字串。範例的最末列依序為 `["total","150","50","60","60","210","52.5"]`，最後兩個數字是四筆明細的總和與平均。每一頁都會重算相同的全表統計，請勿跨頁重複加總。預覽提示包含傳入的資料。

在本機 MCP 可使用 `prompts/get`、`agenticos/checkPrompt` 與 `agenticos/runPrompt`，名稱為 `pivot-review`，上述 JSON 物件放入 `arguments`。需允許 `table_query`。範本固定保留首列欄名與兩種總計，需自訂選欄、隱藏總計或變更輸出格式時可直接呼叫[表格查詢](../table-tools/README.md#每欄總計與全表統計)。

## 比較對話容量

在「比較對話容量」貼入含 `messages` 的對話 JSON，或按範例按鈕，再執行範本。結果分開列出可保留全部原文的最小候選容量，以及沿用既有摘要時無須再摘要的最小候選容量。窄視窗可捲動表格查閱各欄。預覽提示會包含原文，試算結果只列出計數、範圍與摘要計畫。

範本 ID 為 `context-review`，需要 `context_preview`，參數 `request` 為最多 32 KiB 的 JSON 字串。完整欄位、CLI 範例和已存對話的用法見[對話上下文與自動摘要](../../docs/conversation-context.md#比較對話容量)。

## 資料夾空間分析

在 Linux 或 Mac App 的 Linux 桌面選擇「資料夾空間分析」，輸入該環境內的絕對路徑並執行。切換「類型」、「修改時間」、「配置大小」會沿用同一次掃描。展開分組可查看實際配置空間最大的兩個檔案及相對路徑。要更新資料請重新執行。

三種分組會重複顯示同一批檔案，請分開判讀。類型統計包含資料夾等中繼資料，另外兩種只計入一般檔案。稀疏檔的邏輯大小可能大於實際配置空間。硬連結只計一次，不追蹤符號連結，不跨掛載點。若有讀取失敗或略過的項目，畫面會列出數量。結果含檔名，分享前請確認。

~~~sh
agenticos-monitor disk-usage /etc/agenticos 2 --types --ages --sizes --files --json
agenticos --local-tool directory_file_rankings '{"path":"/etc/agenticos","group_by":"overview","limit":"2"}'
printf '%s\n' '{"path":"/etc/agenticos"}' | agenticos --local-tool --run-prompt directory-space - --allow directory_file_rankings
agenticos --mcp --allow directory_file_rankings
~~~

MCP 可直接呼叫 `directory_file_rankings`。`group_by` 支援 `type`、`age`、`size` 或 `overview`，`limit` 為每組 1 到 8 筆。也可將 `{"name":"directory-space","arguments":{"path":"/etc/agenticos"}}` 傳給 `agenticos/checkPrompt` 或 `agenticos/runPrompt`。預檢只核對參數與權限，執行時才存取資料夾。

## 程序讀寫排行

在 Linux 選「程序讀寫排行」，選好指標後按「執行範本」。兩次掃描間隔一秒，只比較兩次都能讀取、PID 與啟動時間相同且相關計數器沒有倒退的程序。每個程序按自身取樣間隔計算速率。長條顯示所選指標相對於第一名的比例。

| 取樣類別 | 讀取、寫入、合計的指標值 | 速率單位 |
| --- | --- | --- |
| 儲存讀寫 | `read`、`write`、`total` | B/s，寫入按核心標記髒頁的時間記帳 |
| 邏輯讀寫 | `logical_read`、`logical_write`、`logical_total` | B/s，包含快取及管線 |
| 系統呼叫 | `read_calls`、`write_calls`、`calls` | calls/s，包含通訊端，與裝置 IOPS 不同 |

例如要找出寫入較多的程序，可選「儲存寫入」。表格只列出該指標有活動的前十名。「全部讀取」和「全部寫入」涵蓋所有可比對程序，包含榜外和只在另一個方向有活動的程序。JSON 的 `compared_rates` 提供 `read`、`write` 和 `unit`。若 `compared_processes` 為零，兩項累加值為零，介面顯示未知。權限限制、已退出程序以及已回收子程序的記帳都會影響結果，請勿將合計當作整機磁碟吞吐量。

```sh
agenticos-monitor top-io --sort write --json
agenticos --local-tool rank_io_processes '{"metric":"write"}'
printf '%s\n' '{"metric":"write"}' | agenticos --local-tool --run-prompt process-io -
agenticos --mcp --allow rank_io_processes
```

標準 MCP 可用 `tools/call` 呼叫 `rank_io_processes`，參數為 `{"metric":"write"}`。也可將 `{"name":"process-io","arguments":{"metric":"write"}}` 放入 `agenticos/checkPrompt` 或 `agenticos/runPrompt` 的 `params`。預檢只驗證參數和權限，不會執行取樣。

## 記憶體增減與壓力

在 Linux 選擇「記憶體增減與壓力」並按「執行範本」，不需填寫參數。第一步取樣程序的常駐記憶體（RSS），兩次掃描之間等待一秒。增加與減少各列出最多十筆，長條使用相同尺度。只比對 PID 和啟動時間都相同的程序。程序名稱下方是 PID，可用來繼續查詢「程序樹記憶體」。

第二步讀取系統容量、可用記憶體與交換空間。「記憶體停等」顯示核心最近 10 秒的平均值。「部分工作」涵蓋至少一項工作因記憶體而停等的時間，「全部工作」則只計入所有非閒置工作都停等的時間。未提供的數值會標為未知。兩步的取樣區間不同，共享頁也可能在多個程序重複出現，無法用 RSS 加總判定整機用量或從一次取樣斷定記憶體洩漏。

```sh
agenticos --local-tool --check-prompt memory-changes
agenticos --local-tool --run-prompt memory-changes
agenticos --mcp --allow top_memory_changes,memory_status
```

使用 MCP 時，將 `{"name":"memory-changes","arguments":{}}` 放入 `agenticos/checkPrompt` 或 `agenticos/runPrompt` 的 `params`。只支援標準 MCP 的用戶端可先用 `prompts/get` 取得步驟，再依序呼叫兩個工具。若其中一項工具不可用，範本會從清單隱藏。

## 雙表對帳

選「雙表對帳」或 `reconcile-review` 後按「載入範例」。帳本與對帳單合計都是 90.00，但 A-10 分成兩筆，B-02 退款金額相差 10.00，C-03 僅出現在帳本。執行結果有三個單號待核對，差額絕對值合計為 20.00。同一份資料也能在[雙表對帳](../reconcile/README.md)篩選及複製明細。

## 試算達標分數

1. 選「試算達標分數」，按「載入範例」。範例只填空白欄位。
2. 預設平時成績 84 分、權重 40，期末權重 60、尚未給分。目標為 80 分。「檢查參數」會先檢查資料和權限，「預覽提示」可查看要交給 Agent 的文字。兩者都不會派送工具或呼叫模型。
3. 按「執行範本」。結果顯示目前平均 84.00，期末需要至少 77.34 分。「複製結果」會複製包含步驟名稱的 JSON。

切換範本時，輸入暫存於本次網頁的記憶體。「清除」會清空目前欄位和結果。重新載入網頁會清空草稿。結果表格最多顯示前 20 列，各步驟詳細資料超過 16,000 個字元會節錄。結果超過桌面剪貼簿 16 KiB 限制時，可用下方指令取得完整回應。

## 比較兩版 Agent 輸出

搜尋「Agent 回歸測試」或 `output-regression`，按「載入範例」再執行。兩版的通過率都是 50%，但 A 退步而 B 修復。`comparison.regressions` 和 `comparison.fixes` 都是 1。可將同格式的測試集和輸出交給 [Agent 回歸測試](../output-eval/README.md) 查看可篩選的對照表。

## 查看程序與整機記憶體

在 Linux 選「程序樹記憶體」，填入根 PID 後按「執行範本」。摘要列出分攤後的常駐記憶體、私有常駐量、RSS 與取樣程序數。下方依 PSS 排列前 12 名，長條長度相對於第一名。共用頁可能重複計入 RSS。若有缺漏，請一併查看取樣比例與原因。重按執行即可重新取樣。

「本機負載快照」的記憶體區另列出整機使用比例、可用量與總容量。若有交換空間，也會列出用量。兩份報告可各自複製 JSON。詳見[程序樹記憶體的 CLI、MCP 與欄位定義](../../docs/process-groups.md)。

### 重播測試快照

在隔離的 Linux 測試機上，將相同版本的 `agenticos-monitor` 放入搜尋路徑。以下指令只匯出測試程式自己啟動的程序樹。

~~~sh
AOS_TEST_TREE_EXPORT=1 python3 tests/process_tree_memory_smoke.py ./agenticos > tree.log
sed -n 's/^TREE_FIXTURE //p' tree.log > tree.json
~~~

在已安裝 Playwright、Chromium 和 WebKit 的測試環境可執行 `TREE_FIXTURE=tree.json node tests/agent_workflows_smoke.cjs target/debug/agenticos`。若 WebKit 不在預設位置，可用 `WEBKIT_BIN` 指定啟動程式。測試涵蓋完整、部分、無資料和狹窄視窗，另以固定讀值核對整機容量與交換空間。重播過程不讀取主機的程序明細。

## 本機呼叫

```sh
agenticos --local-tool --prompts
agenticos --local-tool --find-prompts compare_lists
printf '%s' '{"left":"甲\n乙","right":"乙\n丙"}' | agenticos --local-tool --check-prompt list-reconciliation -
printf '%s' '{"left":"甲\n乙","right":"乙\n丙"}' | agenticos --local-tool --run-prompt list-reconciliation -
```

在已啟動桌面且有查詢權限的 Linux 主機，可執行 `agenticos --local-tool --run-prompt render-memory`。第一步查瀏覽器和 WebView 的畫布統計，第二步查最近的桌面畫格。兩項查詢各自取樣，回收的畫布位元組數不能直接當成釋放的顯存。

Agent 透過 `agenticos --mcp` 初始化後可依序送出以下請求。預檢會回傳 `dispatched: false`，實際執行另行呼叫 `agenticos/runPrompt`。

```jsonl
{"jsonrpc":"2.0","id":1,"method":"prompts/list","params":{}}
{"jsonrpc":"2.0","id":2,"method":"prompts/get","params":{"name":"list-reconciliation","arguments":{"left":"甲\n乙","right":"乙\n丙"}}}
{"jsonrpc":"2.0","id":3,"method":"agenticos/checkPrompt","params":{"name":"list-reconciliation","arguments":{"left":"甲\n乙","right":"乙\n丙"}}}
{"jsonrpc":"2.0","id":4,"method":"agenticos/runPrompt","params":{"name":"list-reconciliation","arguments":{"left":"甲\n乙","right":"乙\n丙"}}}
```

範本探索與展開參考 [LocalAI MCP](https://localai.io/features/mcp/index.html)，工具可用性呈現參考 [Codex App Server](https://github.com/openai/codex/blob/main/codex-rs/app-server/README.md) 的 `mcpServerStatus/list`。本機呼叫沿用 AgenticOS 的 [MCP 預檢與權限機制](../../docs/mcp-preflight.md)。
