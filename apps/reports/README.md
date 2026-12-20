# 收支報表與檔案容量分布

從應用程式庫開啟「收支報表」或「檔案容量分布」。可先按「載入範例」，或直接貼上不含標題列的 CSV、TSV。按「產生報表」或在輸入區按 Ctrl / Command + Enter。視窗縮小時，欄名會移到各數值旁。

畫面每頁最多 12 組，摘要及長條占比都以篩選後的全部資料計算。複製表格或 JSON 只取本頁，每次最多 16 KiB。表格首欄會加單引號以避免試算表把分類或路徑當成公式。需要原始名稱時請選 JSON。

## 單一幣別收支

每列依序填日期、分類、金額和選填的備註。收入為正、支出為負。金額最多九位整數、兩位小數，計算時用整數分，輸出以十進位字串保留兩位小數。請先把不同幣別分開。備註不會出現在報表中。

```sh
agenticos --cashflow <<'JSON'
{"data":"2026-11-29,交通,-80\n2026-12-02,銷售,200\n2026-12-02,文具,-25.50","group":"category","from":"2026-12-01","to":"2026-12-31"}
JSON
```

上例篩選後有兩筆，收入 200.00，支出 25.50，淨額 174.50。期間包含起訖日。預設按分類的支出遞減排列，也可用 `"group":"month"` 依年月排列。色條顯示支出占比。

## 逐層找出占空間的資料夾與檔案

在「檔案容量分布」貼上沒有標題列的清單，將分組方式切換到「逐層瀏覽」，按「產生報表」。每個資料夾的大小包含所有子目錄。點資料夾名稱查看下一層，「上一層」會回到原本的頁碼。「回清單根層」可直接返回頂層。容量占比依目前所見目錄的全部項目計算。要跨目錄找出最大的檔案，改用「檔案路徑排行」。

```sh
agenticos --storage-report <<'JSON'
{"group":"tree","scope":"src","data":"120,src/main.rs\n80,src/lib/a.rs\n60,src/lib/b.rs\n10,README"}
JSON
agenticos --storage-report --directory ./apps tree
agenticos --storage-report --directory ./apps file
```

第一個範例的 `summary.bytes` 是 `"260"`。其中 `lib` 共 140 位元組，`main.rs` 為 120 位元組。桌面可以複製 JSON 取得精確的位元組數。CLI 掃描時以指定目錄為根層，要看下一層，請把 `--directory` 改成該子目錄。

本機工具 `storage_report` 與工作範本 `storage-review` 使用相同的 JSON 請求。分組可選 `category`、`extension`、`folder`、`tree` 或 `file`。

- `tree` 在 `items` 以 `kind` 區分 `folder` 和 `file`。省略 `scope` 時從清單根層開始，絕對路徑先歸到 `/`。用完整的目錄名稱指定範圍，例如 `src/lib`。支援相對路徑中的 `.`，拒絕 `..`。指定範圍內沒有檔案時會回報錯誤。匯入清單不會實際開啟這些路徑。
- `file` 依完整路徑分組，相同路徑出現多次會累加大小及筆數。容量相同時按名稱排序。所有分組皆採邏輯大小，請勿將父層與下層數字再相加。
- 若已授權 Agent 讀取本機目錄，可用 `directory_disk_usage` 或 `directory_largest_files` 查詢實際配置的磁碟空間。這兩個工具對硬連結與磁碟區塊的計算方式和清單報表不同。

## 找出占用空間最多的檔案類別

將「分組方式」改為「檔案類別」並產生報表。按類別名稱會列出該類別的完整路徑和大小，按「回類別總覽」可回到所有類別。這兩個動作會沿用清單、大小條件和基準。想知道哪些資料夾放了大型模型，可以將類別篩選設成「模型權重」，輸入 `>=1GiB`，再切換到「逐層瀏覽」。

分類與[檔案搜尋](../../docs/file-search.md)共用檔名規則，只判斷最後一個副檔名，英文字母不分大小寫。檔名為 `.png` 的隱藏檔歸入其他檔案。`data.zip` 資料夾中的 `a.JpG` 歸入圖片。檔案內容、實際編碼和用途不影響分類。

| 類別代碼 | 檔案類別 | 類別代碼 | 檔案類別 |
| --- | --- | --- | --- |
| `images` | 圖片 | `audio` | 音訊 |
| `video` | 影片 | `documents` | 文件 |
| `archives` | 壓縮檔 | `packages` | 安裝套件 |
| `disk-images` | 磁碟映像 | `models` | 模型權重 |
| `code` | 程式碼與設定 | `other` | 其他檔案 |

```sh
agenticos --storage-report --directory ./apps category
agenticos --storage-report --directory ./apps file --category code --size '>=1KiB'
agenticos --storage-report --compare ./舊版 ./新版 category
agenticos --local-tool storage_report '{"request":"{\"data\":\"100,src/app.rs\\n250,pic.JPG\\n150,src/app.js\",\"group\":\"file\",\"category\":\"code\"}"}'
```

`group` 決定如何整理資料，`category` 篩選單一類別。最後一例會列出兩個程式檔，合計 250 位元組。圖片歸入 `excluded`，共 1 筆 250 位元組。同一檔案若同時不符合類別和大小條件，只會排除一次。比較兩份清單時，兩邊各自套用相同條件，基準的排除數量在 `baseline_excluded`。只有基準清單包含的類別仍能點開查看移除項目。


## 比較兩次清單的容量變化

想找出哪個資料夾長得最快，可先選擇「逐層瀏覽」，匯入資料夾或貼上清單，產生報表後按「設為基準」。原清單會保留在「基準清單」，可展開核對。之後再選同一個資料夾，或貼上另一份清單並按「比較容量」。基準與目前資料可以分別使用 CSV 或 TSV。

「還原清單」將基準放回空白輸入區。「移除基準」只留下目前清單。「清除」會清掉兩份資料。視窗關閉後不保留基準。要隔天再比較，可在目標目錄外保存 `--inventory` 的輸出。

```sh
agenticos --storage-report --inventory ./專案 > ./原始容量.json
agenticos --storage-report --compare - ./專案 tree < ./原始容量.json
agenticos --storage-report --compare ./舊版 ./新版 file 0 --size '>=1MiB'
```

第二行以標準輸入讀取原始清單，第三行直接掃描兩個目錄。兩個目錄各限 100,000 個項目，預設分組為 `tree`，也可選 `category`、`file`、`extension` 或 `folder`。直接掃描可比較空目錄，略過的非一般檔案數分別見 `baseline_skipped` 與 `skipped`。使用保存的清單時，基準略過數為 `null`。

### 交給本機 Agent

將下列物件編碼為 JSON 字串，放進 MCP 工具 `storage_report` 或工作範本 `storage-review` 的 `request`。工具只使用提交的兩份清單。每份清單 1 至 4,096 筆，合併後整份請求上限 64 KiB。省略 `baseline_format` 時，基準沿用目前清單的 `format`。

```sh
agenticos --storage-report <<'JSON'
{"group":"tree","baseline":"40,影片/片頭.mov\n4,備份/舊檔.zip","data":"28,影片/片頭.mov\n8,圖片/封面.png"}
JSON
```

上例從 44 B 變成 36 B，`summary.delta_bytes` 為 `"-8"`。影片減少 12 B，圖片新增 8 B，備份移除 4 B。點「備份」仍可查看只在基準中出現的檔案。每項及摘要都以十進位字串記錄 `baseline_bytes`、`bytes` 與 `delta_bytes`，相減在本機以整數完成。摘要涵蓋範圍內的全部分組，每頁的長條都以 `max_abs_delta_bytes` 作為相同的刻度。

- 以容量差絕對值由大到小排列，同值再依筆數差絕對值及分組名稱、類型排序。只出現在一側的分組仍會列出。以 `baseline_count` 和 `count` 區分缺少項目與 0 B 的空檔案。
- `added_groups` 與 `removed_groups` 代表某組只出現在目前或基準清單。`changed_groups` 計算兩邊皆有且容量或筆數改變的組數。若兩個檔案一增一減恰好抵銷，可切到「檔案路徑排行」查看個別變化。此結果無法判斷檔案內容是否相同，也不追蹤更名或搬移。
- `size` 會分別篩選兩側。同一檔案若剛好跨過門檻，可能只剩一側符合，請核對 `baseline_excluded`、`excluded`。比較計算邏輯大小，不能用來推算磁碟可釋放空間。

## 依單檔大小篩選

在「單檔大小」輸入條件後按「產生報表」。留白表示不限。切換資料夾或翻頁時會保留條件。每筆檔案先按邏輯大小篩選，再依類別、副檔名、路徑或資料夾統計。同一路徑的多筆紀錄也各自判斷。

| 條件 | 符合的單檔大小 |
| --- | --- |
| `0` | 空檔案 |
| `>=10MiB` | 至少 10,485,760 位元組 |
| `1.5KiB..2KB` | 1,536 到 2,000 位元組，含兩端 |
| `..1MB` | 不超過 1,000,000 位元組 |
| `>1GB` | 大於 1,000,000,000 位元組 |

可用 `<`、`<=`、`=`、`>=`、`>`、雙點範圍或單一數值。省略單位時按位元組計。KB 至 TB 使用 1,000 進位，KiB 至 TiB 使用 1,024 進位，不分大小寫。數值與單位之間不加空格，小數必須能精確換算為整數位元組。

```sh
agenticos --storage-report --directory ./apps file --size '>=10KiB'
agenticos --storage-report <<'JSON'
{"group":"tree","size":"1.5KiB..2KB","data":"1536,src/a\n2000,src/b\n900,src/c"}
JSON
```

範例中 `src` 包含兩個符合條件的檔案，共 3,536 位元組。MCP 的 `storage_report` 和工作範本 `storage-review` 都接受相同 JSON 字串。指定 `size` 時，`summary` 及占比只統計符合的項目，`excluded` 列出目前目錄範圍內被排除的筆數、總位元組和最大單檔。篩選後無符合檔案時回傳空清單，指定不存在的樹狀目錄仍會回報錯誤。`skipped` 另計掃描時跳過的符號連結及特殊檔案。各頁的摘要相同，只計一次。

## 檔案清單與目錄掃描

每列是位元組數與路徑。匯入時接受斜線和反斜線，副檔名的英文字母一律轉成小寫，空字串表示無副檔名。可改按直屬父目錄分組。重複的列會重複計入。

```sh
agenticos --storage-report <<'JSON'
{"format":"tsv","group":"folder","data":"120\tsrc/main.rs\n80\tsrc/lib.rs\n10\tREADME"}
JSON
agenticos --storage-report --directory ./apps extension
```

桌面版按「選擇資料夾…」，在原生視窗中選定目錄後，預設以「逐層瀏覽」開啟。事先選擇的檔案類別和大小條件會保留。清單已有內容時請先清除。清單包含隱藏檔，只列相對路徑與邏輯大小，不讀檔案內容。切換分組、篩選或進入子目錄會沿用同一份清單。若檔案有異動，請清除後重新選擇。

CLI 可以把同一份清單交給另一個報表程序，或把 JSON 作為 MCP 的 `storage_report` 請求。

```sh
agenticos --storage-report --inventory ./apps/reports | agenticos --storage-report
```

匯入上限為 4,096 筆，含 JSON 轉義最多 63 KiB，保留 1 KiB 給篩選及分頁。相對路徑須為 UTF-8，最多 384 位元組，不能含反斜線或控制字元。遇到無法表示的檔名、讀取失敗或超出限制會停止，不回傳部分清單。大型資料夾可改用 `--directory` 直接彙總。

兩種掃描都跳過符號連結及非一般檔案，`--directory` 另在 `skipped` 記錄數量。每個硬連結各計一次。邏輯大小可能與實際佔用磁碟空間不同。掃描期間的檔案變動可能影響統計。

掃描上限為 64 層和 100,000 個項目，每次最多回傳 50 組。以 `agenticos --storage-report --directory ./apps folder 50` 重新掃描並略過前 50 組。讀取失敗、非 UTF-8 檔名、控制字元或群組名稱超過 384 位元組時會回報錯誤。

## Agent 介面

| 應用程式 ID | 本機與 MCP 工具 | 唯讀範本 |
| --- | --- | --- |
| `office.cashflow` | `cashflow_report` | `cashflow-review` |
| `utilities.storage-report` | `storage_report` | `storage-review` |

兩種工具的 `request` 都是 JSON 字串。上限為 64 KiB、4,096 筆。預設 `format` 為 `csv`。用 `limit` 選每頁 1 至 50 組，預設 20 組。把 `next_offset` 傳給下一次的 `offset`，直到它為 `null`。MCP 和網頁訊息都不能指定主機路徑。桌面版只允許前景的容量報表開啟原生資料夾選擇器。

```sh
agenticos --local-tool storage_report '{"request":"{\"data\":\"120,src/main.rs\\n80,src/lib.rs\"}"}'
agenticos --local-tool --run-prompt cashflow-review '{"request":"{\"data\":\"2026-12-02,文具,-25.50\"}"}'
agenticos --mcp --allow cashflow_report,storage_report
```

MCP 完成初始化後可呼叫以下工具。

```json
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"cashflow_report","arguments":{"request":"{\"data\":\"2026-12-02,文具,-25.50\"}"}}}
```
