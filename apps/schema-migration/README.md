# 規格遷移測試

在應用程式庫的「開發工具」開啟「規格遷移測試」`development.schema-migration`。貼入新舊兩份 JSON Schema，再貼入同一批 API 回覆、工具參數或模型輸出，每行一筆 JSON。按「執行測試」或 Ctrl／Command + Enter。

範例將數量的允許範圍從 0 到 10 改成 1 到 20。兩版都通過三筆，但第 2 行的 0 現在被拒絕，第 3 行的 12 則改為通過。點「新拒絕」可以查看原因，點行號會選取原始樣本。按「對調」可檢查反向遷移。空白行不參與計數，行號仍按原文計算。

報告只反映所提供的樣本。即使沒有新拒絕，也不能推論兩份規格對所有輸入都相容。建議先納入邊界數字、選填欄位、空值、歷史資料及原本應被拒絕的案例。若僅要批次驗證一份規格，將原規格填為 `true`。

## 終端機

```sh
agenticos --schema-migration - <<'JSON'
{"before":{"type":"integer","minimum":0,"maximum":10},"after":{"type":"integer","minimum":1,"maximum":20},"samples_jsonl":"5\n0\n12\n\"1\""}
JSON
```

在自動化流程中可分別提供兩份規格與樣本檔。用 `--samples -` 從標準輸入讀取 JSONL。

```sh
agenticos --schema-migration --before old.json --after new.json --samples cases.jsonl --filter regressed --fail-on regression
```

預設輸出 JSON 報告。使用以下條件時，若整批樣本中任一筆觸發條件，會先輸出報告，再以非零狀態退出。篩選和分頁只影響明細。

| 參數 | 觸發條件 |
| --- | --- |
| `--fail-on regression` | 原本通過，現在拒絕 |
| `--fail-on failure` | 未通過新規格 |
| `--fail-on change` | 兩版的通過與拒絕結果不同 |

JSON 請求模式將 `filter`、`offset` 和 `limit` 放在請求物件中。分檔模式使用同名的命令列選項。若 JSON 或規格無效，命令回報錯誤，不輸出部分報告。

## 本機 MCP 和 Agent

呼叫 `schema_migration`，將上述 JSON 請求以字串傳入 `request`。直接工具、按需工具、桌面 Agent 與 `schema-migration` 工作範本使用相同格式。Agent 工作流程可讀取 `/summary/regressed` 判定新拒絕數。Mac App 亦可從「本機工具」選取此工具。

```sh
agenticos --local-tool schema_migration '{"request":"{\"before\":true,\"after\":{\"type\":\"integer\"},\"samples_jsonl\":\"1\\nnull\"}"}'
```

| `filter` | 意義 |
| --- | --- |
| `all` | 全部，預設值 |
| `regressed` | 新拒絕 |
| `accepted` | 新通過 |
| `passed` | 皆通過 |
| `rejected` | 皆拒絕 |

`summary` 統計整批樣本，`matched` 為符合篩選的筆數。`items` 依行號排列，`before` 和 `after` 各列出第一個問題的 JSON Pointer 與關鍵字，通過則為 `null`。路徑空字串代表根節點，超過 256 位元組時路徑為 `null`。若要逐一查看其他問題，可將選取的樣本貼到[結構化輸出檢查](../output-check/README.md)。

`offset` 從 0 起算，`limit` 為 1 至 16，預設 12。遇到長欄名時每頁可能較短，請依 `next_offset` 取下一頁，直到值為 `null`。桌面「複製本頁 JSON」包含整批統計及本頁明細。

## 資料與限制

- 兩版共用現有結構化輸出驗證器的規則和運算上限。不解析外部引用，未知條件、重複鍵、精度會流失的數字和格式錯誤均會中止測試。
- JSON 請求上限為 64 KiB，包含跳脫字元。工作範本另有 32 KiB 參數上限。超出限制請分批處理。
- 工具在本機逐行比對，不呼叫模型或重送 API 請求。報告省略樣本值，路徑仍可能含識別碼或其他敏感欄名。與 Agent 共用前應先移除敏感資料。
