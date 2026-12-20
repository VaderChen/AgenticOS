# 環境設定比對

從應用程式庫的「開發」開啟「環境設定比對」。左側貼上基準和目標兩份 `.env` 文字，按「比對」。例如將範例檔當作基準，將部署設定當作目標，就能查出目標漏了哪些名稱。

- 按「缺少」「多出」「值不同」或「相同」篩選。按行號可直接選取輸入框裡的變數名稱。
- 「重複定義」和「目標空值」可以與上述分類重疊。「待檢查」涵蓋所有差異、重複及目標空值，每個變數只算一次。
- 「對調」交換基準和目標並重新比對。「清除」會清空兩份輸入與當前報表。
- 「複製本頁報表」會複製本頁 JSON，包含名稱、行號、狀態、統計與續頁位置，省略設定值。

輸入框會顯示原文。傳入代理、對話或 MCP 的原始請求也含有原文，請先移除敏感資料。要核對本機設定檔，可在自己的終端機使用下列檔案模式，只分享輸出的報表。變數名稱本身也可能帶有專案資訊。

## CLI 與持續整合

```sh
agenticos --env-compare --files .env.example .env
agenticos --env-compare --files .env.example .env missing 0 --fail-on missing
printf '%s\n' '{"base":"PORT=3000\nREGION=west","target":"PORT=8000"}' | agenticos --env-compare -
```

`--files` 後面依序是基準檔、目標檔、選填的篩選條件及從零開始的起始索引。只有 CLI 明確指定 `--files` 才會開啟檔案。一般輸入可以是 JSON 引數或標準輸入。兩份檔案必須是 UTF-8，合計最多 64 KiB。JSON 模式的上限包含整份請求的編碼、引號和跳脫字元。

`--fail-on` 可指定 `missing`、`duplicates`、`empty` 或 `review`。檢查命中時仍會寫出 JSON，並以非零狀態結束。判斷依據為完整摘要，不受目前篩選或頁碼影響。若輸入格式無效則不產生報表。

## 本機 MCP

工具名為 `env_compare`。`request` 是 JSON 字串，參數內容與 CLI 的 JSON 模式相同。以下範例可以接在 MCP 初始化之後使用。

```json
{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"env_compare","arguments":{"request":"{\"base\":\"PORT=3000\\nREGION=west\",\"target\":\"PORT=8000\",\"filter\":\"review\"}"}}}
```

也可以直接用本機命令調用。

```sh
agenticos --local-tool env_compare '{"request":"{\"base\":\"PORT=3000\\nREGION=west\",\"target\":\"PORT=8000\"}"}'
```

這兩個範例會報告 `PORT` 值不同、缺少 `REGION`，`summary.review` 為 2。工具只處理傳入的文字，無法透過 MCP 指定檔案或取用系統環境。代理可用 `agenticos/checkTools` 預檢，亦可在 `desktop.calculate_flow` 讀取 `/summary/missing`。

| 欄位 | 用途 |
| --- | --- |
| `base`、`target` | 兩份設定文字。省略一側視為空檔，兩側合計至少一筆 |
| `filter` | 預設 `all`，可用 `review`、`missing`、`extra`、`changed`、`same`、`duplicates`、`empty` |
| `limit`、`offset` | 每頁 1 至 50 筆，預設 20 筆。起始索引預設為 0 |
| `summary`、`matched` | 全部名稱的統計，以及符合篩選的名稱數 |
| `page_size`、`next_offset` | 為適應 Apple 工具通道容量，實際頁長可能縮小。將續頁位置傳入下次的 `offset`，直到回傳 null |
| `items` | 按名稱排序。每筆提供 `name`、`status`、`base_lines`、`target_lines`、`target_empty` 和 `duplicate` |

## 比對規則

每份最多 512 筆定義。支援 UTF-8 BOM、LF、CRLF、空行、註解、`export KEY=value` 和 `KEY=value`。名稱區分大小寫，使用英文字母、數字或底線，開頭不可為數字，最長 64 個字元。重複名稱列出所有行號，從 1 起算，以最後一次定義比較。空字串與沒有定義分開計算。

未加引號時去除首尾空白，值開頭或空白之後的 `#` 開始註解。引號內保留空白和 `#`。單引號依字面處理，雙引號支援 `\\`、`\"`、`\n`、`\r` 和 `\t`，其他跳脫保留反斜線。每行只接受一筆定義，不支援跨行引號。工具不執行指令、不展開變數，也不會套用設定。
