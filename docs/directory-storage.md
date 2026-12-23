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

## 比較兩個資料夾的內容

Mac 版在「本機工具 → 檔案容量分布 → 比較資料夾」選取左右資料夾，按「開始比對」。Linux 版在檔案管理員的「取得資訊」選擇「比較資料夾」。原本的容量比較 `--compare` 依檔案大小計算增減，`--compare-folders` 會檢查同一路徑、同樣大小的兩份檔案是否連內容也相同。

Mac 視窗可交換左右、停止掃描、依差異類別篩選，或從指定的一側在 Finder 定位檔案。一般翻頁只切換本批索引。若有跨批提示，上一批或下一批會重新讀取資料夾，篩選也會重設。「複製 JSON」包含這批所有類別的相對路徑，「複製摘要」只含統計。換資料夾時會清除前次結果。操作全程唯讀。

Linux 用 `agenticos` 執行下列命令。Mac 也可改用 App 內的 `Contents/MacOS/AgenticOS`，供本機腳本或 Agent 直接呼叫。

```sh
agenticos --storage-report --compare-folders "$HOME/專案" "$HOME/備份" --summary
agenticos --storage-report --compare-folders "$HOME/專案" "$HOME/備份" --kind content --offset 0 --limit 16
```

| 分類 | 意義 |
| --- | --- |
| `all` | 全部差異及未檢查項目 |
| `left_only`、`right_only` | 只在這一側出現。整個目錄缺少時只計一次 |
| `content` | 一般檔案的長度或內容不同 |
| `type` | 同名項目類型不同，例如檔案與目錄 |
| `link_target` | 符號連結儲存的路徑不同，不會讀取指向的檔案 |
| `unchecked` | 無法檢查，例如權限不足、特殊檔案或僅在雲端的 Mac 檔案 |

以相對路徑和原始檔名位元組配對，包含隱藏項目。只比較資料內容，權限、時間及延伸屬性不列為差異。兩側累計最多讀取 32,768 個名稱，遞迴深度最多 40 層。遇到掃描上限時檢查 `limited`，深度上限的目錄會列入 `unchecked`。若掃描期間偵測到檔案被替換，請在檔案穩定後重試。

`counts` 代表所有已掃描項目的分類統計，`matched` 為篩選後總數。預設每批 100 筆，`--limit` 可填 1 至 32,768。回覆接近傳輸上限時會提早分批，依 `next_offset` 取下一批，直到它為空值。`rows_truncated` 表示本批明細未涵蓋所有符合項目，包含略過前面頁面的情況。每次命令重新讀取資料夾，若內容有變動，請從 0 重新查詢。

`equal` 為 `true` 表示全部檢查完成且相同，`false` 表示已有確認的差異，`null` 表示尚無已知差異但資料不完整。非 UTF-8 路徑透過 `path_hex` 保留原始位元組。

### 本機 Agent

Linux 的 `host_directory_compare` 保留原有的前 16 筆結果。使用 `host_directory_compare_page` 可按分類翻頁。左右路徑須為絕對路徑，起點 `start` 是從 0 起算的十進位字串。每次最多回傳 16 筆。只需統計時用 `kind` 為 `summary`，`start` 為 `0`。

```sh
agenticos --local-tool host_directory_compare_page '{"left":"/tmp/project","right":"/tmp/backup","kind":"left_only","start":"0"}'
```

一般和按需 MCP 使用相同參數，沿用桌面帳號權限。Mac App 的 MCP 仍限於純計算，選取資料夾或明確指定本機 CLI 路徑才會讀檔。

## 找出內容相同的檔案

在 Mac App 的「本機工具」中打開「檔案容量分布」，選「重複檔案」。選取資料夾，可用「單檔大小篩選」指定範圍，再按「開始掃描」。掃描中可以停止。完成後按路徑旁的放大鏡在 Finder 中定位，按「複製 JSON」取得這一頁的相對路徑與整體統計，或按「複製摘要」只分享不含檔名、路徑的統計。這個視窗獨立於容量清單及基準比較，關閉後會保留原本的清單。

在 AgenticOS 檔案管理員中，開啟資料夾的資訊，選擇「重複檔案」。也可以執行下列命令。

```sh
agenticos --storage-report --duplicates "$HOME/Downloads" --size '>=10MiB'
agenticos --storage-report --duplicates "$HOME/Downloads" --offset 16 --limit 16
agenticos --storage-report --duplicates "$HOME/Downloads" --summary
agenticos-monitor disk-duplicates "$HOME/Downloads" --size '1MB..20MB' --json --progress
```

前三個命令也適用於 Mac App 內的 `Contents/MacOS/AgenticOS`。最後一個命令在 Linux 執行，會把進度輸出到標準錯誤。省略 `--size` 可掃描所有非空檔案。範圍包含兩端，`1MB` 為 1,000,000 位元組，`1MiB` 為 1,048,576 位元組。含有大於或小於符號的條件請加引號。

指定 `--offset` 或 `--limit` 會啟用分頁。起點從 0 開始，每頁可列 1 至 16 組。下一頁沿用篩選條件，把回覆的 `next_offset` 當作起點。每次翻頁會重新掃描，不會把檔案清單存到磁碟。若目錄內容變動，排名也可能改變。使用 `--summary` 只回傳統計，不能同時指定分頁。

Linux 本機 MCP 可呼叫 `directory_duplicate_files`，只需絕對目錄 `path`。需要篩選時，改呼叫 `directory_duplicate_files_by_size` 並加上字串 `size`。一般及按需 MCP 都以桌面帳號執行，接受相同參數。Mac App 的 MCP 維持純計算，只有明確指定的本機 CLI 和介面可以啟動掃描。

```sh
agenticos --local-tool directory_duplicate_files_page '{"path":"/tmp","size":"","offset":"0","limit":"3"}'
agenticos --local-tool directory_duplicate_files_page '{"path":"/tmp","size":"","offset":"0","limit":"0"}'
agenticos --local-tool directory_duplicate_files_by_size '{"path":"/tmp","size":">=10MiB"}'
```

分頁工具的參數都是字串。`size` 留空代表不限大小，`limit` 可填 1 到 3，起點與筆數都填 0 表示只要摘要。

掃描器不會刪除檔案。它排除空檔、符號連結和其他掛載點，同一個檔案的硬連結只算一次。Mac 會略過系統標示為僅在雲端的項目。通過大小篩選且長度相同的檔案才會讀取內容並比對 SHA-256，讀取前後會檢查檔案身分及版本。對於至少 4 MiB 的檔案，若剩餘比對額度足以涵蓋取樣和完整比對，先從頭、中間與尾端各讀 16 KiB。若分散抽取的前四份樣本都相同，其餘檔案直接進行完整比對。取樣只用於排除相異內容，所有列出的副本都經過完整比對。

| JSON 欄位 | 判讀方式 |
| --- | --- |
| `groups_found`、`groups` | 前者是已找到的群組總數。後者預設依重複容量由大到小，CLI 和 Mac 每頁最多 16 組，檔案管理員 4 組，MCP 每頁 3 組。 |
| `copies`、`files` | 每組的檔案總數和最多 4 個相對路徑。無法以 UTF-8 表示的名稱另附 `path_hex`。 |
| `duplicate_logical_bytes` | 每組按單檔長度乘以「份數減一」計算。總計涵蓋未列出的群組。共用區塊、硬連結和稀疏檔案都會影響實際能釋放的空間。 |
| `entries_scanned`、`bytes_hashed` | 走訪過的項目數與實際比對的位元組數，含取樣。若所有檔案都相同，可能稍多於檔案長度總和。 |
| `sampled_out` | 取樣即排除的檔案數，為零時省略。 |
| `offset`、`next_offset` | 本頁起點和下一頁起點，末頁不含下一頁起點。 |
| `summary_only` | 摘要模式為 true，群組陣列為空，仍保留完整統計及未完成狀態。 |
| `excluded_size`、`skipped_offline` | 大小不符的非空檔案項目數與僅在雲端的項目數。這兩個欄位為零時省略。 |
| `limited`、`read_errors` | 掃描觸及上限、讀取失敗或檔案在讀取期間變動時，結果可能不完整。縮小範圍後再查。 |

單次最多走訪 100,000 個項目、64 層子目錄，保留 32,768 個候選檔案及 8 MiB 的相對路徑，最多比對 64 GiB。掃描期間定期檢查時間，一般命令為 100 秒，Agent 查詢為 12 秒。

### 額外獨占空間

按檔案長度排序時，完全共享區塊的複本仍會占據排名。Mac 的「重複檔案」視窗可選「額外獨占」後重新掃描。下列第一行也適用於 Mac App 的命令列。Linux 的活動監視器及本機 MCP 使用相同計算。

```sh
agenticos --storage-report --duplicates "$HOME/Downloads" --private --size '>=1MiB'
agenticos-monitor disk-duplicates "$HOME/Downloads" --private --summary --json
agenticos --local-tool directory_duplicate_space '{"path":"/tmp","size":"","offset":"0","limit":"3"}'
agenticos --local-tool directory_duplicate_space '{"path":"/tmp","size":"","offset":"0","limit":"0"}'
```

Linux MCP 的 `directory_duplicate_space` 和 `directory_duplicate_files_page` 共用分頁參數，需要分別授權。摘要不含路徑，統計涵蓋所有已確認的重複群組。Mac 的本機工具 MCP 不接受主機目錄掃描。

每份檔案先查詢獨占區塊。若只有一個硬連結，取已確認的獨占位元組作為這份檔案的估算值。若仍有其他硬連結或無法判定，這份估算值為零。每組將估算相加，再扣除當中最小的一份，相當於保留一份估算值最小的檔案。這個算法不指定要保留或移除哪個路徑。請另外核對檔案是否仍在使用，以及權限、標籤和資源分支等差異。內容比對範圍為檔案的主要資料。

群組按額外獨占量由大至小排列，同分時依重複容量和路徑決定先後。每組最多列四條相對路徑，優先顯示獨占量較大的單一連結檔案。其餘複本仍納入該組統計。未加 `--private` 的輸出和排序維持原樣。

| JSON 欄位 | 判讀方式 |
| --- | --- |
| `space.extra_private_bytes` | 全部重複群組或單一群組的額外獨占估算。快照、後續寫入及共享區塊歸屬變動都會影響實際釋放量。 |
| `space.allocated_bytes` | 同一範圍內每份檔案配置的總和，等於 `private_bytes`、`shared_bytes` 和 `unclassified_bytes` 相加。共享區塊在各份檔案分別計入。 |
| `space.linked_files`、`space.linked_private_bytes` | 仍有其他硬連結的檔案數與其已確認的獨占量，包含掃描資料夾以外的連結。 |
| `space.unclassified_files`、`space.unclassified_bytes` | 無法確認區塊歸屬的份數和配置大小。此時畫面的額外獨占數字加上 ≥，沒有已知額外獨占量時顯示破折號。 |
| `groups[].files[].space` | 單檔的 `allocated_bytes`、`private_bytes` 和硬連結數 `links`。未判定的 `private_bytes` 為 `null`。 |

只有選用此模式才會在完整讀取時查詢區塊。Mac 使用已開啟檔案的 APFS 屬性，Linux 使用 FIEMAP，不輸出實體位址。掃描使用相同的檔案內容讀取額度。目錄路徑在記憶體中共用，8 MiB 的相對路徑上限仍按每筆完整路徑核算。

在支援區塊複製的本機磁碟，可用 `python3 -B tests/duplicate_space_smoke.py "$bin"` 驗證共享複本、部分改寫、硬連結、稀疏檔及分頁。`bin` 指向 Mac App 的執行檔或 Linux 的 `agenticos`。
