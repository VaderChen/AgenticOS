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
| `/handoff` | 查看最新一筆計畫交接摘要 |
| `/handoff ID` | 用清單中的計畫 ID 查閱指定摘要 |

有下一頁時，直接複製清單末尾的指令，例如 `/plans all --after ID GPU`。篩選條件會保留。查閱範圍只限目前對話，摘要提供證據參照，省略工具輸出原文。指令與回覆會保存在對話紀錄中，查閱不會呼叫模型、修改計畫或自動續跑。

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
