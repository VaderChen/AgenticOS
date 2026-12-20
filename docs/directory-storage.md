# 查看資料夾的磁碟用量

在檔案管理員開啟資料夾的資訊，執行目錄用量掃描，再回到資訊摘要。掃描結果提供以下數值。

| 欄位 | JSON 欄位 | 計算範圍 |
| --- | --- | --- |
| 目錄總配置空間 | `allocated_bytes` | 包含目錄本身、子目錄及其他項目的配置區塊 |
| 一般檔案邏輯大小 | `regular_logical_bytes` | 所有一般檔案的長度總和 |
| 一般檔案配置空間 | `regular_allocated_bytes` | 同一批一般檔案的配置區塊總和，每區塊以 512 位元組計 |
| 略過重複硬連結 | `duplicate_links` | 已經計入的項目再次出現的次數 |

稀疏檔的長度可能遠大於配置空間，小檔案的配置空間也可能大於長度。這兩個數值的差額無法直接用來估算刪除檔案能釋放多少空間。檔案系統可能共用資料區塊，掃描範圍外也可能存在其他硬連結。

```sh
agenticos-monitor disk-usage "$HOME" 10 --json
```

本機 MCP 工具 `directory_disk_usage` 接受絕對路徑 `path` 及字串 `limit`（1 至 16）。排行筆數不影響總計。掃描含隱藏項目，不跟隨樹內的符號連結。判讀結果前請先檢查 `read_errors`、`skipped_mounts` 和 `skipped_cycles`，確認是否有未能納入的目錄。

## 找出內容相同的檔案

在 Mac App 的「本機工具」中打開「檔案容量分布」，選「重複檔案」。選取資料夾，可用「單檔大小篩選」指定範圍，再按「開始掃描」。掃描中可以停止。完成後按路徑旁的放大鏡在 Finder 中定位，或按「複製 JSON」取得包含相對路徑的報表。這個視窗獨立於容量清單及基準比較，關閉後會保留原本的清單。

在 AgenticOS 檔案管理員中，開啟資料夾的資訊，選擇「重複檔案」。也可以執行下列命令。

```sh
agenticos --storage-report --duplicates "$HOME/Downloads" --size '>=10MiB'
agenticos-monitor disk-duplicates "$HOME/Downloads" --size '1MB..20MB' --json --progress
```

第一個命令也適用於 Mac App 內的 `Contents/MacOS/AgenticOS`。第二個命令在 Linux 執行，會把進度輸出到標準錯誤。省略 `--size` 可掃描所有非空檔案。範圍包含兩端，`1MB` 為 1,000,000 位元組，`1MiB` 為 1,048,576 位元組。含有大於或小於符號的條件請加引號。

Linux 本機 MCP 可呼叫 `directory_duplicate_files`，只需絕對目錄 `path`。需要篩選時，改呼叫 `directory_duplicate_files_by_size` 並加上字串 `size`。一般及按需 MCP 都以桌面帳號執行，接受相同參數。Mac App 的 MCP 維持純計算，只有明確指定的本機 CLI 和介面可以啟動掃描。

```sh
agenticos --local-tool directory_duplicate_files_by_size '{"path":"/tmp","size":">=10MiB"}'
```

掃描器不會刪除檔案。它排除空檔、符號連結和其他掛載點，同一個檔案的硬連結只算一次。Mac 會略過系統標示為僅在雲端的項目。通過大小篩選且長度相同的檔案才會讀取內容並比對 SHA-256，讀取前後會檢查檔案身分及版本。

| JSON 欄位 | 判讀方式 |
| --- | --- |
| `groups_found`、`groups` | 前者是已找到的群組總數。後者依重複容量由大到小，CLI 和 Mac 最多列 16 組，檔案管理員 4 組，MCP 3 組。 |
| `copies`、`files` | 每組的檔案總數和最多 4 個相對路徑。無法以 UTF-8 表示的名稱另附 `path_hex`。 |
| `duplicate_logical_bytes` | 每組按單檔長度乘以「份數減一」計算。總計涵蓋未列出的群組。共用區塊、硬連結和稀疏檔案都會影響實際能釋放的空間。 |
| `entries_scanned`、`bytes_hashed` | 走訪過的項目數與實際比對的內容位元組數。 |
| `excluded_size`、`skipped_offline` | 大小不符的非空檔案項目數與僅在雲端的項目數。這兩個欄位為零時省略。 |
| `limited`、`read_errors` | 掃描觸及上限、讀取失敗或檔案在讀取期間變動時，結果可能不完整。縮小範圍後再查。 |

單次最多走訪 100,000 個項目、64 層子目錄，保留 32,768 個候選檔案及 8 MiB 的相對路徑，最多比對 64 GiB。掃描期間定期檢查時間，一般命令為 100 秒，Agent 查詢為 12 秒。
