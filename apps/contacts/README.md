# 聯絡人

「聯絡人」使用本機通訊錄。可以搜尋姓名、公司、電話、電子郵件，標記常用聯絡人，或把聯絡資訊複製到剪貼簿。「寫郵件」會在郵件程式開啟草稿，寄送須另行操作。

## 比較與合併

1. 打開「可能重複」，選擇要保留的聯絡人，按「比較與合併」。
2. 有多筆候選時，先選擇另一筆。電話或信箱可能由不同的人共用，請先核對身分。
3. 姓名、公司、電話或信箱有差異時，逐欄選擇要保留的值，再按「預覽結果」。空白欄位會自動補上。無須選擇時會直接進入預覽。
4. 核對預覽後按「確認合併」。系統保留目前的聯絡人識別碼並移除另一筆獨立紀錄。確認前可以按「上一步」改選，按「取消」或 Esc 離開。合併後會回到全部清單，顯示保留的聯絡人。

比對範圍涵蓋整本通訊錄。信箱忽略英文字母大小寫，電話比對數字，空白不列入比對。只共享姓名不會列為候選。電話差異只在空格、括號、小數點或短橫線時沿用目前的格式。國碼加號、分機符號或特殊撥號字元有差異時仍會要求核對。

任一筆為常用，合併後仍為常用。兩筆不同的備註會以空行隔開，沒選為主要欄位的不同值會逐行附在備註末尾。備註以 512 個 UTF-16 編碼單元為上限，超過時不會截斷或寫入，請先編輯原始資料。其他視窗或代理變更通訊錄後，舊預覽失效，請取消、重新整理並再次核對。

## CLI 與本機 MCP

在標準輸入傳入一個 JSON 物件。直接用 CLI 時由 `op` 指定操作。

```sh
printf '%s\n' '{"op":"contacts_query","duplicates":true}' | agenticos --contacts
```

透過本機工具或 MCP 呼叫時，工具名稱已決定操作，請把其餘參數編碼成 `request` 字串，省略 `op`。可用以下命令提供只讀的候選查詢和預覽。

```sh
agenticos --find-tools app:office.contacts --json
agenticos --local-tool contacts_query '{"request":"{\"duplicates\":true}"}'
agenticos --mcp --allow contacts_query,contacts_merge_preview
```

| 操作 | 參數與結果 |
| --- | --- |
| `contacts_query` | 可用 `text`、`favorites`、`duplicates` 篩選，或以 `matches_for` 指定目前的識別碼，取得其他重複候選。每頁 16 筆，續頁沿用篩選及 `revision`，將 `next_offset` 傳入 `offset`。用 `id` 單獨查詢會提供完整紀錄及郵件連結。 |
| `contacts_create` | 需帶 `revision` 和 `contact`。姓名 `name` 必填，可另填 `organization`、`phone`、`email`、`note` 和布林值 `favorite`。 |
| `contacts_update` | 帶 `revision`、`id` 和要更新的 `contact` 欄位，省略的欄位不變。 |
| `contacts_delete` | 帶 `revision` 和 `id`，只刪除該筆。 |
| `contacts_merge_preview` | 帶 `revision`、`id` 與 `other_id`。先看 `keep`、`other` 與 `conflicts`。補上 `choices` 後重新預覽，核對 `result` 與 `ready`。 |
| `contacts_merge` | 使用者確認後才授權此工具，帶入相同的版本、兩個識別碼和選擇。只接受實際衝突欄位及 `keep`、`other` 兩種來源。成功回傳保留的 `id`、移除的 `removed_id` 和新版本。 |

以下例子假設姓名及公司有衝突。請用查詢取得的實際版本和識別碼取代範例值。

```json
{
  "op": "contacts_merge_preview",
  "revision": "目前版本",
  "id": "保留的識別碼",
  "other_id": "併入的識別碼",
  "choices": {"name": "keep", "organization": "other"}
}
```

`missing` 會列出尚未選擇的欄位，`note_too_long` 表示備註超長。寫入時會鎖定通訊錄，重新驗證版本與兩筆資料，一次替換資料檔。若回傳 `contacts_changed`，請重新查詢，勿直接重送舊選擇。預覽與單筆查詢會傳回備註，清單不含備註。

## 驗證

在專案根目錄建置主機服務後執行下列測試。WebView 測試需要 Playwright Core、Chromium 和 WebKit。測試使用隔離資料夾。

```sh
cargo build --locked --bin agenticos
python3 tests/contacts_smoke.py target/debug/agenticos
python3 tests/workspace_operations_smoke.py target/debug/agenticos
node tests/contacts_webview_smoke.cjs target/debug/agenticos
```
