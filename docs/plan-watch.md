# 追蹤 Agent 計畫

`agenticos --plan-status` 讀取已儲存的計畫。加上 `--watch` 後，第一次讀取就會輸出當下狀態，此後僅在輸出內容改變時再次輸出。加上 `--json` 可讓腳本逐行讀取 JSON，每行都是完整快照。

## 在目前對話查閱進度

在已儲存的桌面或網頁對話中，單獨送出一行指令即可查閱本機紀錄。網頁的「對談」模式沒有附件時，輸入 `/` 會顯示指令提示。點選可填入指令，按 Esc 可關閉提示。

| 指令 | 用途 |
| --- | --- |
| `/plans` | 由新到舊列出計畫、進度與下一步，每頁最多 12 筆 |
| `/plans resumable` | 找出可接續的計畫 |
| `/plans question` | 找出正在等待回答的計畫 |
| `/plans all GPU` | 在所有狀態中搜尋 GPU |
| `/plans failures tool:cli.system_load` | 找出指定工具曾執行失敗的計畫 |
| `/plans regressed` | 找出原本成功、現在失敗的未完成步驟 |
| `/plans repeated` | 找出同一工具呼叫連續失敗的未完成步驟 |
| `/plans recovered` | 找出曾失敗且最近一次明確回覆已成功的工具呼叫 |
| `/plans unresolved` | 列出未完成步驟中尚未排除的工具失敗 |
| `/handoff` | 查看最新一筆計畫交接摘要 |
| `/handoff ID` | 用清單中的計畫 ID 查閱指定摘要 |
| `/compare` | 若最新一筆計畫是副本，對照它和來源計畫的驗收 |
| `/compare ID` | 指定副本的 ID，逐步對照兩次執行 |

有下一頁時，直接複製清單末尾的指令，例如 `/plans all --after ID GPU`。篩選條件會保留。查閱範圍只限目前對話，摘要提供證據參照，省略工具輸出原文。指令與回覆會保存在對話紀錄中，查閱不會呼叫模型、修改計畫或自動續跑。

## 對照計畫副本

先送出 `/plans`。如果來源與副本都保存在目前對話，副本下方會列出可直接使用的 `/compare ID`。比較表列出兩邊的步驟狀態及驗收條件。相同條件各自使用該次驗收開始後的讀值。尚未取樣時不沿用舊資料，定義不同時會列出差異。查閱不會重跑任務。

內建 Agent 可呼叫 `desktop.plan_compare`，參數 `plan_id` 留空表示最新計畫，回傳 `source_id`、`plan_id` 及 `markdown`。對話版省略步驟成果原文。如需完整的本機報告，可執行 `agenticos --plan-report --compare "$PLAN_ID"`。

## 追蹤單一計畫

```sh
agenticos --plan-status "$PLAN_ID" --watch --until step --timeout 300 --json
```

- `--until step` 等到完成步數高於首次讀取的值。單純增加回合數、更新檢查點或等待模型重試，都不算完成一步。
- `--until attention` 等到需要啟動、接續、回答問題或處理回合上限。使用 `step` 時遇到這些情況也會停止，以免一直等不到下一步。
- 指定計畫完成或取消時一定停止。省略 `--until` 則會跨越暫停和提問，持續等到計畫結束。

讀取最後一行的 `state` 和 `next_action`，即可分辨完成、取消、等待回答和其他暫停情況。追蹤成功結束只代表達到停止條件。

## 等待下一筆工具結果

```sh
agenticos --plan-status "$PLAN_ID" --watch --until reading --timeout 300 --json
```

第一次讀取會記錄已有的證據。從當前步驟起，有新工具結果寫入快照就會停止。最後一行的 `new_readings` 列出此次新增的證據參照，可逐筆交給 `agenticos --plan-evidence`。若使用純文字模式，參照會列在以 `reading` 開頭的行。

- 同一步驟收到完全相同的工具、參數、路徑及輸出，或只是將暫存結果合併到步驟清單，都不會重複通知。
- 工具回報失敗也會產生證據。接手前先查看證據的 `state`，再決定下一個動作。
- 計畫需要操作、已完成或取消時也會停止。此時若無新證據，輸出會省略 `new_readings`。逾時不會取消計畫。

## 等待特定工具回覆

若只想在系統負載查詢失敗時接手，或等待修正後的成功回覆，可依需要擇一執行下列指令。

```sh
agenticos --plan-status "$PLAN_ID" --watch --until failure --tool system_load --timeout 300 --json
agenticos --plan-status "$PLAN_ID" --watch --until success --tool system_load --timeout 300 --json
```

`--tool` 精確比對工具名稱，忽略大小寫。`system_load` 和 `cli.system_load` 均可比對 `cli.system_load`。省略時接受任何工具。若要接收該工具的任意新回覆，改用 `--until reading`。

追蹤開始前已有的證據不會觸發停止。追蹤期間仍會輸出進度變更，只有符合條件的新參照才會列入 `new_readings`。無法判定結果的 CLI 回覆不計入成功或失敗。等待成功只比對工具名稱與結果，不要求呼叫參數與上次失敗相同。若要列出已有恢復紀錄的計畫，可查詢 `--state recovered`。若計畫先結束或需要操作，請檢查 `next_action`，不要只根據程序結束判斷工具結果。

## 等待同一呼叫的結果改變

當同一工具分別檢查多個資源，使用以下指令等待其中一組呼叫從失敗轉為成功，或從成功轉為失敗。

```sh
agenticos --plan-status "$PLAN_ID" --watch --until recovered --tool system_load --timeout 300 --json
agenticos --plan-status "$PLAN_ID" --watch --until regressed --tool system_load --timeout 300 --json
```

追蹤從第一份快照的首個未完成步驟開始。同一步驟內，工具名稱、路徑與參數都相同才會配對。略過無法判讀的回覆，首次成功或首次失敗只建立基準。省略 `--tool` 可同時追蹤所有工具，各組呼叫分別判斷。

例如某組呼叫依序成功、失敗、成功，即使兩次成功的回覆相同，最後一次仍可觸發 `recovered`。如果在讀取下一份快照前又失敗，就繼續等待恢復。已存在的轉換、連續成功時數值改變或批次併入步驟，都不會重複通知。

`new_readings` 列出觸發轉換的證據參照，可能與較早的參照相同。第一筆的 `matched_step` 另有轉換前的 `failure_reference`（恢復）或 `success_reference`（再次失敗）。純文字模式依序輸出 `prior` 和 `reading`。若先遇到提問、暫停或計畫結束，請確認是否有 `new_readings` 再判斷結果。這些查詢不會重跑工具或修改計畫。

## 批次工具進度與交接

以 `agenticos --plan-status "$PLAN_ID" --json` 查閱單一計畫，或在目前對話使用 `plan_status`。批次尚未合併時，當前步驟的 `batch` 會依呼叫順序列出位置 `position`、工具名稱 `tool` 和狀態 `state`。位置從 1 開始，即使後面的工具先回覆也不會改變。用 `plan_evidence` 查詢該步驟亦可取得同一份清單。

| 狀態 | 接手時的判斷 |
| --- | --- |
| `pending` | 尚無保存的回覆，先查看計畫狀態，避免重複派送。 |
| `ok` | 工具回報成功，可用 `reference` 查閱結果。 |
| `failed` | 工具回報失敗，可用 `reference` 查閱原因。 |
| `unknown` | 已有回覆，仍需查閱原始證據確認結果。 |

`agenticos --plan-report --handoff "$PLAN_ID"` 與對話中的 `plan_handoff` 也會列出這些狀態。批次摘要不含工具參數或輸出原文。合併後 `batch` 會消失，已保存的結果仍可用原參照查閱。

## 追蹤篩選結果

```sh
agenticos --plan-status --state question --watch --until match --json
agenticos --plan-status --state active --query "整理" --watch --until empty --json
```

`match` 等到清單至少有一筆，`empty` 等到沒有符合的計畫。兩者均需提供 `--state` 或 `--query`，首次查詢即符合時會直接結束。文字模式的空清單沒有資料列，腳本建議用 JSON 讀取空陣列。

`--state retrying` 只列出仍在等待重試時間的計畫。即使桌面沒有寫入新快照，追蹤器也會在最近的重試時間重新檢查。移出這份清單代表等待期已過，實際執行結果須查看計畫的後續狀態。

## 等待時限

`--timeout` 接受 1 至 86400 秒的整數，從開始追蹤起計算。收到更新或其他計畫有變更都不會重新計時。若期限到達仍未符合條件，指令會在標準錯誤輸出提示並以非零狀態結束。停止追蹤不會暫停、取消或修改計畫。

## 追蹤尚未排除的工具失敗

在計畫視窗的狀態選單選「尚未排除」，或使用 `/plans unresolved tool:system_load`。同一步驟內，工具名稱、路徑和參數完全相同的呼叫，以最後可判定的結果為準。無法解析的回覆不會清除失敗。已完成步驟、已完成或已取消計畫不再列入。需要查歷史紀錄時請用 `failures`。

```sh
agenticos --plan-status --state unresolved --watch --until empty --timeout 600 --json
```

清單起初為空時指令會立即結束。清單清空只代表沒有符合條件的失敗，請另查計畫是否成功完成。

已解鎖桌面的 MCP 工具 `desktop.search_plans` 可傳入 `{"state":"unresolved","query":"tool:system_load","after":""}`。每份計畫回傳首個符合步驟內最近一筆尚未排除的失敗參照。將 `matched_step.failure_reference` 交給 `desktop.plan_evidence` 查閱內容。對話與 MCP 限目前對話，終端機查詢指定資料目錄的計畫快照。

### 找出連續失敗的計畫

在桌面計畫清單選「連續失敗」，或在對話輸入 `/plans repeated`。只檢查未結束計畫的未完成步驟。同一步驟內，工具、路徑與參數都相同，且最近兩次可判定結果均失敗才會列出。成功會中斷連續失敗的紀錄。無法判讀的回覆不計入次數。

例如，以下指令會等到系統負載查詢連續失敗才結束追蹤，最長等候五分鐘。

```sh
agenticos --plan-status --state repeated --query tool:system_load --watch --until match --timeout 300 --json
```

MCP 可向 `desktop.search_plans` 傳入 `{"state":"repeated","query":"tool:system_load","after":""}`。在第一個符合條件的步驟中，`matched_step.failure_reference` 指向前次失敗，`matched_step.reading_reference` 指向最新失敗。兩次回覆內容完全相同時可能共用參照。篩選不會重跑工具。

### 找出成功後又失敗的操作

在計畫清單選「成功後失敗」，或輸入 `/plans regressed tool:system_load`。同一未完成步驟中，工具、路徑和參數均相同，且曾成功、最近一次明確結果失敗才會列出。連續失敗仍會列出，直到重試成功、步驟完成或計畫結束。未知結果不改變判定。同一步驟有多組符合條件的呼叫時，優先顯示最近失敗的一組。

```sh
agenticos --plan-status --state regressed --query tool:system_load --json
```

MCP 可向 `desktop.search_plans` 傳入 `{"state":"regressed","query":"tool:system_load","after":""}`。把 `matched_step.success_reference` 和 `matched_step.reading_reference` 分別交給 `plan_evidence`，就能對照最近成功與最新失敗的回覆。

### 核對重試結果

在計畫視窗選「重試已成功」，或在對話輸入 `/plans recovered tool:system_load`。同一步驟內，工具名稱、路徑與參數都相同，且曾失敗、最近一次可判定的回覆成功才會列入。這項查詢包含已結束的計畫。無法判定的回覆不會取代上次明確結果。如果同一次呼叫之後又失敗，就不再顯示為重試成功。

```sh
agenticos --plan-status --state recovered --query tool:system_load --json
```

使用 MCP 的 `desktop.search_plans` 時傳入 `{"state":"recovered","query":"tool:system_load","after":""}`。每份計畫只顯示第一個符合的步驟。`matched_step.failure_reference` 指向該步驟符合條件的最近一筆失敗，`matched_step.reading_reference` 指向相同呼叫最近的成功回覆。可分別交給 `desktop.plan_evidence` 查閱。一份計畫若仍有其他呼叫失敗，可能同時出現在「尚未排除」和「重試已成功」中。

## 核對提問中已恢復的工具操作

若要確認哪些操作在重試後已解除問題，可直接讀取提問的工具紀錄。查詢只讀取現有結果，不會重新執行工具，也不要求該提問已建立計畫。

```sh
agenticos --tool-log --latest-question --recovered --summary-json
agenticos --tool-log --latest-question --recovered --json
agenticos --tool-log --question 3 --recovered --state state_verified --json
agenticos --tool-log --latest-question --unresolved --json
```

同一提問可跨多次接續執行。系統依工具名稱、命名空間與正規化參數比對操作。若 A、B 兩份檔案都讀取失敗，重試 A 成功後，`--recovered` 只列出 A 的恢復回覆，`--unresolved` 仍列出 B 的問題。再次成功讀取 A 不會取代原先的恢復證據。若 A 又失敗，舊證據就會退出恢復清單。省略兩個選項即可查看歷次紀錄。

寫入結果不明時，只有確認狀態的回覆能消除疑慮。若是中斷後遺失結果的唯讀查詢，重新取得相同目標的結果即可。系統先核對完整提問，再按狀態、文字或 JSON 欄位篩選。只搜尋錯誤訊息時，請留意恢復回覆通常不包含原來的錯誤文字。

桌面 MCP 使用 `desktop.list_tool_results`，例如傳入 `{"tool":"","cursor":"recovered:latest:0"}`。以 `recovered:turn:summary` 查看目前提問的統計，或用 `recovered:state_verified:question:3:0` 核對第 3 則訊息所屬提問的確認紀錄。請沿用回覆中的 `next_cursor` 翻頁，將 `result_ref` 交給 `read_tool_result` 讀取原始回覆。
