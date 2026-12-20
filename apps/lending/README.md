# 物品借還

在 AgenticOS 開啟「物品借還」即可記錄物品借給誰、向誰借了物品、約定何時歸還，以及尚未歸還的數量。應用程式識別碼為 `office.lending`，提供繁體中文、英文、日文與韓文介面。

## 操作

1. 按「新增借還」或 Ctrl／⌘ + N，選擇借出或借入。填寫品名、對方、數量、單位及借用日。約定歸還日和備註可留白。
2. 從「尚未歸還」或「已逾期」找到物品。按「歸還」可登記全部或部分數量。例如借出三支腳架，先收回一支，清單顯示未還兩支，進度條顯示已還三分之一。
3. 點品名可查看逐筆歸還、編輯期限、撤回最近一次歸還或刪除整筆資料。撤回與刪除都會先要求確認。還清後會自動移到「已還清」。
4. 按 Ctrl／⌘ + F 可搜尋品名、對方或備註。類別可篩選借出或借入。側欄數字按篩選後的紀錄筆數統計，「即將到期」包含今天，選擇 0 天可單看今天。逾期與即將到期的紀錄同時列在尚未歸還。
5. 「複製本頁」可把本頁資料貼到試算表。純文字欄位會加上單引號以避免被當成公式。

每次查詢按執行環境的本機日期判斷期限。日期以畫面上的「今天」為準。若長時間停留在同一畫面，按「重新整理」更新結果。資料由目前環境的帳號保管，預設路徑為 `~/.local/share/agenticos/lending.json`。若設定絕對路徑的 `XDG_DATA_HOME`，則使用該目錄下的 `agenticos/lending.json`。Mac 主機和各個 Linux 環境的帳本與時區可能不同。資料包含往來對象與備註，請留意帳本和剪貼簿的存取權限。

## CLI 與本機 MCP

查詢尚未歸還的紀錄、列出本機工具，以及另開唯讀 MCP 服務的範例如下。每行可獨立使用。

```sh
printf '%s\n' '{"op":"lending_query","view":"open"}' | agenticos --lending
agenticos --find-tools app:office.lending --limit 12 --json
agenticos --local-tool lending_query '{"request":"{}"}'
agenticos --mcp --allow lending_query,lending_history
```

直接使用 `--lending` 時從標準輸入讀取一個含 `op` 的 JSON 物件。使用 MCP 或 `--local-tool` 則透過工具名稱選擇操作，把其餘欄位編碼為 `request` 字串，禁止在字串內另指定 `op`。

| 工具 | 欄位和用途 |
| --- | --- |
| `lending_query` | 可傳 `view` 選擇 `open`、`overdue`、`soon`、`closed` 或 `all`。可傳 `text`、`direction` 和 `days`，預設 7 天，可用 0 至 365。 |
| `lending_history` | 傳 `revision`、`id` 及選填的 `offset`，按登記順序由新到舊讀取歸還明細。 |
| `lending_create` | 傳 `revision` 和 `item`。必填 `direction`（借出為 `lent`，借入為 `borrowed`）、`name`、`person`、`quantity`、`unit`，選填 `start`、`due`、`note`。 |
| `lending_update` | 傳 `revision`、`id` 和包含變更欄位的 `item`。將 `due` 設為空字串可取消期限。總量不能少於已還量。 |
| `lending_return` | 傳 `revision`、`id`、`amount` 及選填的 `date`。歸還量必須為正整數且不超過餘量。 |
| `lending_undo_return` | 傳 `revision`、`id`，只撤回該筆物品最後一次歸還。 |
| `lending_delete` | 傳 `revision`、`id`，刪除該筆物品及其全部歸還紀錄。 |

先查詢取得 `revision`，每次異動後使用回傳的新版本。清單和明細每頁八筆，`next_offset` 為空值代表沒有下一頁。清單續頁時保留原本的篩選，帶入 `revision`、`today` 和下一個 `offset`。如收到 `lending_changed`，請重新查詢並核對現況，避免重複歸還。

日期採 `YYYY-MM-DD`。借用日和歸還日預設今天，不能填未來。期限和歸還日均不能早於借用日，後續歸還也不能早於前次歸還。每筆數量限 1 至 1,000,000，最多 2,048 筆借還，合計最多 32,768 筆歸還。請求上限為 4,096 位元組。品名、對方、單位、備註及搜尋文字分別限制為 120、100、24、320 和 160 個 UTF-8 位元組。

## 驗證

在專案根目錄執行。瀏覽器測試需可載入 Playwright Core、Chromium 與 WebKit，另可用 `GAMES_WEBKIT_BIN` 指定 WebKit 執行檔。測試在暫存帳號讀寫。Mac App 的原生桌面測試階段為 `lending-a`。

```sh
cargo build --locked --offline -p agenticos --bin agenticos
python3 -B tests/lending_smoke.py target/debug/agenticos
python3 -B tests/workspace_operations_smoke.py target/debug/agenticos
node tests/lending_webview_smoke.cjs target/debug/agenticos
```
