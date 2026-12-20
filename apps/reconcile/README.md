# 雙表對帳

在應用程式庫開啟「雙表對帳」 `office.reconcile`。按「載入範例」時，帳本和對帳單各合計 7,620.50，仍有 4 個單號待核對，差額絕對值合計為 1,680.00。點選任一核對狀態可篩選單號，再按一次顯示全部。也可從「篩選單號」選擇「待核對」。

## 整理資料

兩欄使用相同的 CSV 或 TSV 格式，不含標題列。每列依序填單號、金額。兩表請先統一幣別與正負方向，退款可以填負數。可只貼入一邊，另一邊留空。按「開始對帳」或在輸入欄按 Ctrl + Enter 或 ⌘ + Enter 執行。工具只處理提供的資料，不會連線到銀行、入帳或付款。

| 核對狀態 | 篩選值 | 判斷方式 |
| --- | --- | --- |
| 僅帳本 | `ledger_only` | 對帳單沒有這個單號 |
| 僅對帳單 | `statement_only` | 帳本沒有這個單號 |
| 金額不同 | `mismatch` | 兩側都有資料，合計不同 |
| 明細不同 | `netted` | 合計相同，筆數或個別金額不同 |
| 逐筆相符 | `matched` | 每個金額及其出現次數都相同，順序不限 |

差額為帳本減對帳單。某一側缺漏時，畫面顯示「—」，JSON 使用 `null`，計算差額時以零計。即使只有一筆零元，另一邊缺漏也要核對。表格優先列出待核對且差額絕對值大的單號。桌面每頁 12 個單號，複製本頁表格時會在第一欄前加單引號，讓試算表以文字處理。JSON 保留去除首尾空白後的單號。

## 從單號查到來源列

點選單號或用鍵盤聚焦後按 Enter。範例中的 B-204 兩表合計都是 2,400.00。帳本第 2、3 列分別為 900.00 和 1,500.00，對帳單第 1 列為 2,400.00。三筆都無法按相同金額逐筆配對，會保留給你核對。按「只看未配對」可暫時隱藏已配對的項目。按「返回單號」會回到原來的頁面和篩選條件。

同一單號、同一金額（含正負號）的紀錄以原始順序一對一配對。兩表若各有多筆同額資料，第一筆配第一筆，第二筆配第二筆。工具不推斷拆帳或合併入帳。配對順序只供定位，無法證明兩筆資料代表同一交易。

查詢明細時，在原本的請求加入字串 `reference`。例如查詢保留前導零的單號 01，帳本有兩筆 50，對帳單只有一筆。第 1 列已配對，因此只會列出帳本第 2 列。

~~~sh
agenticos --reconcile-report '{"ledger":"01,50\n01,50","statement":"01,50","reference":"01","filter":"review"}'
agenticos --reconcile-report --files 帳本.csv 對帳單.csv csv review 0 --reference 01
agenticos --local-tool reconcile_report '{"request":"{\"ledger\":\"01,50\\n01,50\",\"statement\":\"01,50\",\"reference\":\"01\",\"filter\":\"review\"}"}'
~~~

明細模式的 `filter` 可用 `all`、`review`（未配對）或 `matched`（已配對）。`detail` 提供該單號的兩側合計、差額、配對組數與各側未配對筆數。`groups` 計算篩選後的結果列數，每組配對算一列。先依帳本原順序列出，再接上對帳單剩下的項目。分頁方式與總表相同。

每筆 `items` 含 `amount`、`ledger_row` 和 `statement_row`。列號從 1 起算，依各表原始資料列計數，包含其他單號。未配對的一側為 `null`。查無指定單號時會回報錯誤。未指定 `reference` 時維持原本的總表格式。

## 終端機與本機 Agent

可直接傳入 JSON 或從標準輸入讀取。下例中兩邊都是 90.00。A-10 的兩筆金額合併成了一筆，B-02 相差 -10.00，C-03 只見於帳本，三個單號都需核對。

~~~sh
agenticos --reconcile-report - <<'JSON'
{"ledger":"A-10,60\nA-10,40\nB-02,-20\nC-03,10","statement":"A-10,100\nB-02,-10","filter":"review"}
JSON
~~~

只有獨立 CLI 可指定兩個本機檔案。兩個檔名後可依序填格式、篩選值、起點。

~~~sh
agenticos --reconcile-report --files 帳本.csv 對帳單.csv csv review 0
~~~

MCP 用戶端用 `tools/call` 呼叫 `reconcile_report`，參數 `request` 是一段 JSON 字串。也可開啟「Agent 工作範本」或從本機執行唯讀範本 `reconcile-review`。

~~~sh
args='{"request":"{\"ledger\":\"A-10,60\\nA-10,40\\nB-02,-20\\nC-03,10\",\"statement\":\"A-10,100\\nB-02,-10\",\"filter\":\"review\"}"}'
agenticos --local-tool reconcile_report "$args"
agenticos --local-tool --run-prompt reconcile-review "$args"
~~~

## 欄位與限制

- `ledger` 與 `statement` 都要提供，無資料的一側用空字串。`format` 預設為 `csv`，也接受 `tsv`。每表至多 4,096 列，整份 JSON 請求含跳脫字元上限為 64 KiB。檔案模式先檢查各檔，再套用相同的請求上限。分批時請把相同單號在兩表的所有明細放在同一批。
- 單號去除首尾空白後限 1 到 128 個 UTF-8 位元組，不含控制字元，保留前導零並區分大小寫。金額最多九位整數、兩位小數，省略千分位與幣別符號。內部以整數分計算，輸出是保留兩位小數的字串。
- `filter` 預設為 `all`，可填上表中的狀態或 `review`。後者包括除逐筆相符外的所有單號。`offset` 從 0 開始，`limit` 預設 20，可填 1 到 50。`groups` 是篩選後的單號數，`items` 是本頁資料。將 `next_offset` 帶入下頁的 `offset`，直到傳回 `null`。
- `summary` 涵蓋全表，不受篩選或分頁影響。`difference` 是淨差額，`absolute_difference` 為各單號差額的絕對值合計。兩項都為零時仍需檢查 `review`，確認有無單邊缺漏或相同總額下的明細差異。
