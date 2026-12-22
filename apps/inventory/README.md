# 物品庫存

在「應用程式」的「生產力」開啟「物品庫存」。按「入庫」或 Ctrl／⌘ + N 登記品名、數量和單位。可另外填位置、批號及到期日。每批都有獨立識別碼，可點品名盤點或刪除。刪除前會再確認一次。

按 Ctrl／⌘ + F 搜尋品名、位置或批號。分類數字是符合搜尋與位置條件的批次數。「有庫存」包括仍有餘量的逾期批次。「即將到期」依本機日期計算，包含今天和選定期間最後一天。「複製本頁」可將目前最多 8 批複製成以定位字元分欄的文字。文字欄加上單引號前綴，避免試算表將品名當成公式。

## 批次盤點

1. 先選位置或搜尋品名，再按「批次盤點」。需要找回已用完的批次時，請先選「全部批次」或「已用完」。
2. 對照品名、位置、批號和日期，填寫實際數量。留空可略過該批。填 0 會將該批數量歸零，仍保留這筆批次紀錄。可換頁繼續，最多一次盤點 24 批。
3. 從試算表複製一欄數量，貼在第一筆對應的實際數量欄。數值按目前頁面的順序填入，空白列保留原先輸入。若超出本頁、超過批次上限、含多欄或任何一筆不是有效整數，整欄都不會貼上。
4. 按「核對差異」檢查已填各批的帳面、實際與差額。盤盈、盤虧和相符按批次計數，不會混加不同單位的數量。需要修改時按「返回修改」，再次核對後才會開放確認。
5. 按「確認盤點」一次儲存所有差異。若沒有差異可直接關閉。取消或按 Esc 會捨棄未儲存的輸入。若在核對期間庫存有變動或日期跨日，請關閉對話框，待庫存重新整理後再盤點。

## 領用規則

1. 按某批的「領用」，填數量後按「預覽扣量」。選取的那批決定品名、位置及單位。系統會從這三項都相同的所有批次選貨，包含目前搜尋結果之外的批次。
2. 先扣最早到期的存貨。同效期依入庫順序，未設效期的排最後。當天到期仍可用，已逾期或已用完的批次會略過。例如 A 批還有 2 包且先到期，B 批還有 8 包，領 5 包會用完 A 批，B 批剩 5 包。
3. 核對明細後按「確認領用」。改數量須再次預覽。庫存不足、跨日或其他程式已修改資料時，整筆都不扣。遇到版本衝突請取消對話框並重新核對。若通訊中斷，先重新整理確認餘量。

## 本機 CLI 與 MCP

使用同一個執行環境與桌面帳號才會共用資料。在 Mac App 中，請在該桌面的 Linux 終端機執行以下指令。Mac App 主機端的純計算 MCP 不會讀寫桌面庫存。獨立安裝在 Mac 主機的 agenticos 使用主機帳號自己的資料目錄。資料和寫入鎖分別存放在使用者資料目錄下的 `agenticos/inventory.json`、`agenticos/inventory.lock`。應透過介面修改，避免繞過版本檢查。

```sh
agenticos --find-tools app:office.inventory --json
printf '%s\n' '{"op":"inventory_query","view":"soon","days":14}' | agenticos --inventory
agenticos --local-tool inventory_query '{"request":"{}"}'
agenticos --mcp --allow inventory_query,inventory_pick,inventory_count_preview
```

上例 MCP 僅開放查詢及預覽。需要修改庫存時再將對應工具加入允許清單。使用 MCP 的 `tools/call` 或 `--local-tool` 時，工具名稱決定操作，`request` 是 JSON 物件編碼成的字串，請省略 `op`。例如：

```json
{"name":"inventory_query","arguments":{"request":"{\"view\":\"soon\",\"days\":14}"}}
```

| 工具 | 請求欄位與結果 |
| --- | --- |
| `inventory_query` | 選填 `view`（預設 `stock`，另有 `soon`、`expired`、`empty`、`all`）、`days`（0 到 365，預設 30）、`text`、`location`（完全相符，空字串代表未指定位置）。`anchor_id` 可定位到含指定批次的頁面。 |
| `inventory_create` | 傳入查詢取得的 `revision` 及 `items` 陣列。每筆必填 `name`、`quantity`、`unit`，選填 `lot`、`location`、`expires`。回傳 `created` 識別碼陣列。 |
| `inventory_update` | 傳入 `revision`、`id`、`item`，僅修改提供的欄位。數量為盤點後的絕對數量。 |
| `inventory_count_preview` | 傳入 `revision`、`counts`，可附 `today`。每筆只填 `id` 與實際數量 `quantity`。回傳每筆的帳面數量 `previous`、實際數量 `quantity`、單位 `unit` 與差額 `delta`，不寫入庫存。 |
| `inventory_count` | 傳入預覽回傳的 `revision`、`today` 和原本送出的 `counts`。確認後整批寫入，`applied` 是實際修改的批次數。 |
| `inventory_pick` | 傳入 `revision`、`id` 和正整數 `amount`。可附上 `today`。回傳可用量 `available`、缺口 `shortage` 和預計扣量明細，不改變庫存。 |
| `inventory_withdraw` | 預覽確認後，沿用 `id`、`amount` 及預覽結果的 `revision`、`today`。成功時 `withdrawn` 為扣除總量，回覆僅附前八筆明細。 |
| `inventory_delete` | 傳入 `revision`、`id`，永久刪除單一批次。 |

### 以命令列試算盤點

請先查詢批次，替換範例中的版本和批次識別碼。盤點每次接受 1 至 24 個相異批次。未列出的批次維持原樣。以下命令只查詢與試算。

~~~sh
printf '%s\n' '{"op":"inventory_query","view":"all"}' | agenticos --inventory
printf '%s\n' '{"op":"inventory_count_preview","revision":"目前版本","counts":[{"id":"批次甲","quantity":0},{"id":"批次乙","quantity":12}]}' | agenticos --inventory
~~~

`increased`、`decreased`、`unchanged` 分別表示盤盈、盤虧與相符批次數，`changed` 為有差異的批次數。若確認無誤，改用 `inventory_count`，帶上預覽結果的 `today` 與 `revision`，沿用原本的 `counts`。請勿將含差額的預覽結果直接當成 `counts`。重複識別碼、找不到批次或數量不合法時整批退回。全部相符時版本維持不變。MCP 可單獨開放預覽，寫入需要另行允許 `inventory_count`。

查詢和領用預覽每頁最多 8 筆。若 `next_offset` 有值，保留原條件，帶入回傳的 `today`、`revision` 與 `offset=next_offset`。寫入後沿用新版本。若回傳 `inventory_changed` 請重新查詢及預覽，若回傳 `inventory_shortage` 請核對需求量。

單次請求上限為 4096 位元組（含操作名稱），一次入庫 1 至 24 批。最多 4096 批及 64 個具名位置。品名、單位、位置、批號各限 160、32、80、80 個 UTF-8 位元組。每批數量為 0 至 1,000,000 的整數，到期日使用 YYYY-MM-DD 或空字串。

## 驗證

```sh
python3 -B tests/inventory_smoke.py target/debug/agenticos
python3 -B tests/workspace_operations_smoke.py target/debug/agenticos
node tests/inventory_webview_smoke.cjs target/debug/agenticos
```

介面測試需 Playwright Core、Chromium 和 WebKit，可用 `CHROMIUM_PATH` 和 `WEBKIT_PATH` 指定瀏覽器。Mac 桌面測試使用 `inventory-a` 階段與空白的測試庫存。
