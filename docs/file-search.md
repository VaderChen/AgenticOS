# 依檔案類別、權限與標籤搜尋

在檔案管理員開啟搜尋，選擇條件搜尋或內容搜尋，再按檔案圖示。視窗較窄時，用右側箭頭切換到下一組。再次點選同一條件即可取消，切換頁面會保留其他條件。

可選圖片、文件、音訊、影片、壓縮檔、安裝套件、磁碟映像、模型權重、程式碼與設定，以及其他檔案。類別依副檔名判斷，選取多個類別會找出符合其中任一類別的檔案。

「唯讀」和「可執行」可分別開關。兩者都選時，檔案必須同時符合兩項。權限篩選只列一般檔案，排除目錄與符號連結。搜尋會檢查 Unix 模式位元，不開啟或執行程式來測試權限。實際能否讀寫或執行仍受帳號、ACL 與掛載選項影響。

| 條件 | 比對方式 |
|---|---|
| `perm:readonly` | 擁有者、群組及其他人都沒有寫入位元 |
| `perm:executable` | 至少有一個執行位元 |
| `type:code perm:readonly perm:executable` | 只列出同時符合上述兩項的程式碼與設定檔 |

在目前資料夾的「條件」頁面可用「勾選」取代原選取，或用「加選」、「取消勾選」和「只保留」[調整既有選取](file-selection.md#依條件選取)。這些按鈕只處理目前這一層，搜尋結果頁、垃圾桶及指定子資料夾的搜尋不提供此操作。

## 依檔案擁有者和群組搜尋

在檔案管理員按 Ctrl+F 或 ⌘F，選「條件」或「文字內容」。按右上角的檔案圖示，視窗較窄時用右箭頭翻到擁有者與群組。點選一個條件，或在搜尋欄開頭直接輸入。兩種身分可以一起使用，同一欄位切換時會替換先前的條件，再按一次可取消。

| 要找的項目 | 搜尋條件 |
|---|---|
| 自己擁有的 CSV 檔 | `owner:me kind:file ext:csv` |
| 其他帳號擁有的程式碼或設定檔 | `owner:other type:code` |
| 本人擁有、但群組與目前主要群組不同的項目 | `owner:me group:other` |
| 桌面帳號的主要群組所屬資料夾 | `group:primary kind:folder` |
| 擁有者為 UID 0 的符號連結 | `kind:link owner:0` |
| UID 1000、GID 2000 的項目 | `owner:1000 group:2000` |

`owner:me` 比對執行搜尋的有效 UID，`group:primary` 比對有效 GID。`other` 表示不等於該欄位的身分。這裡只比對檔案目前的歸屬，不推斷建立者或有效讀寫權限。即使帳號同時屬於其他群組，`group:primary` 仍只比對一個 GID。可在檔案資訊查看 UID 和 GID，數字條件使用十進位整數 0 到 4294967294，每欄限一個條件。

名稱搜尋會比對連結本身，即使目標不存在也可找到。內容搜尋只讀取一般檔案。遞迴搜尋會繼續檢查擁有者不同的資料夾內部，仍受原有讀取權限、隱藏項目及搜尋範圍限制。儲存搜尋時保留原始條件，重新開啟時再比對當前身分。

```sh
agenticos --files search-filtered-json "$PWD" 'owner:other type:code -dir:build'
agenticos --files search-content-json "$PWD" 'TODO' --filter 'owner:me group:primary ext:rs'
agenticos --file-selection filter 'owner:me ext:csv' --json
```

前兩個命令搜尋指定目錄。使用歸屬條件的 JSON 結果會附上每個命中的 `uid` 和 `gid`。最後一個命令會取代檔案管理員目前資料夾的勾選，只處理這一層。無效條件會保留原勾選，合法條件找不到符合項目時會清空。

本機 MCP 的 `host_filtered_search` 將條件放進 `query`。`host_filtered_text_search` 將條件放進 `filter`，`query` 留給文字。兩者都使用絕對目錄 `path`。由系統服務呼叫時，`me` 和 `primary` 依執行搜尋的桌面帳號判斷。要勾選目前資料夾的項目，用 `desktop_file_select_filter` 的 `query`，收到 `pending` 時再用 `desktop_file_selection` 的 `info` 核對。

## 依建立、存取或修改日期搜尋

在「條件」或「文字內容」模式按右上角的時間按鈕，在「修改時間」、「存取時間」、「建立時間」之間循環。切換只會變更接下來要設定的欄位。點選今天、昨天、近 7 天、近 30 天或其他日期範圍即可加入條件，重按同一範圍會移除該欄位。不同時間欄位須同時符合。

| 需求 | 條件 |
|---|---|
| 今天建立的 CSV 檔案 | `kind:file ext:csv created:today` |
| 本月建立但保留以前修改日期的文件 | `type:documents created:thismonth modified:<thismonth` |
| 上一季建立的資料夾 | `kind:folder created:lastquarter` |
| 指定日期區間建立且近七天存取的文字檔 | `ext:txt created:2026-01-01..2026-06-30 accessed:last7d` |

三個欄位都以本地日曆日計算。日期區間包含首尾兩日，可留空其中一端。儲存後再執行時，`today`、`last7d` 等相對日期會重新計算。存取時間是否更新則取決於掛載設定。

`created:` 使用檔案系統回報的建立時間。檔名搜尋可比對符號連結本身，內容搜尋只讀一般檔案。遇到無法取得建立時間的候選項目時，搜尋會將其計入 `skipped` 並繼續。勾選作業會停止，保留原本的選取，避免只選到部分項目。

```sh
agenticos --files search-filtered-json "$HOME" 'kind:file ext:csv created:today'
agenticos --files search-content-json "$HOME" '摘要' --filter 'created:last7d ext:txt'
agenticos --file-selection filter 'kind:file created:thisweek' --json
```

本機 MCP 的 `host_filtered_search` 與 `desktop_file_select_filter` 將日期條件放入 `query`。`host_filtered_text_search` 使用 `filter`，將搜尋文字放入 `query`。內容搜尋只回傳檔案路徑與首個符合的行號。若要限定當前資料夾並取代選取，用 `desktop_file_select_filter`。收到 `pending` 後以 `desktop_file_selection` 的 `info` 查詢進度。

## 依標籤搜尋與勾選

在「條件」或「文字內容」模式按標籤圖示，再選顏色。按右上角的「包含標籤」可切換成「排除標籤」。再按同一色即可取消，切換到另一種模式後點選同色會取代原條件。窄視窗用右箭頭換頁。「名稱」模式仍可直接依單色搜尋。

| 需求 | 條件 |
|---|---|
| 紅色或藍色的 PDF，排除同時標灰色的檔案 | `tag:red tag:blue -tag:gray ext:pdf` |
| 沒有標記的資料夾 | `kind:folder tag:none` |
| 最近七天修改、有任一標籤的檔案 | `kind:file -tag:none modified:last7d` |

可用顏色有 `red`、`orange`、`yellow`、`green`、`blue`、`purple`、`gray`。多個包含條件符合任一項即可，排除條件優先。手動輸入時，同一色不能同時包含與排除。符號連結一律略過。讀不到標籤時，搜尋會略過該項並計入無法讀取的數量，避免把它列為未標記。資料夾未符合標籤條件時，仍會搜尋其下的項目。

```sh
agenticos --files search-filtered-json "$HOME" 'tag:red tag:blue -tag:gray ext:pdf'
agenticos --files search-content-json "$HOME" '會議' --filter 'tag:none ext:txt'
agenticos --file-selection filter 'kind:file -tag:none' --json
```

本機 MCP 的 `host_filtered_search` 與 `desktop_file_select_filter` 將條件放在 `query`，`host_filtered_text_search` 則用 `filter`。在「條件」模式按「勾選」只會更新目前資料夾的選取，沿用隱藏檔設定。重新執行儲存的搜尋會讀取當下的標籤。

## 依副檔名有無搜尋

在檔案類別選單選取「無副檔名」或「有副檔名」。切換會取代另一個選項，再按一次即可取消。兩者只列一般檔案，略過資料夾和符號連結。

- `suffix:none` 可找到 `README`、`備忘.` 和 `.env`。若要找沒有副檔名的啟動腳本，可搭配 `perm:executable`。請先移除指定副檔名的 `ext:` 條件。
- `suffix:present` 可找到 `a.tar.gz`、`.env.local` 和格式未知的 `資料.xyz`。搭配 `-ext:gz` 可排除最後一段是 `gz` 的項目。

隱藏檔仍依各入口的顯示規則處理。終端機可用 `agenticos --files search-filtered "$HOME" 'suffix:none'` 檢查包含點檔的結果，Agent 名稱搜尋會略過隱藏項目。

## 依儲存空間搜尋

在同一組選單可選「多重硬連結」和「實佔較小」。兩者都只比對一般檔案，可以搭配權限、類別、大小和文字搜尋。多選時須同時符合。

- `storage:linked` 找出硬連結數大於一的檔案。每個符合的路徑各列一次，其他連結也可能在搜尋範圍外。修改內容會影響所有硬連結，只移除其中一個名稱通常不會釋放資料空間。
- `storage:compact` 找出檔案系統回報的配置空間小於檔案長度的項目，包括部分稀疏檔與壓縮檔。配置空間按 Linux 回報的區塊數乘以 512 位元組計算，不能據此推定刪除後可釋放的容量。

例如 `storage:compact size:1GiB.. sort:size:desc` 依檔案長度從大到小排列至少 1 GiB 的實佔較小檔案。

### 指定磁碟佔用範圍

在條件搜尋或內容搜尋中按磁碟圖示，點「邏輯大小」切換為「已配置空間」。兩組容量條件會各自保留，再次點選同一個容量可取消該條件。「已配置空間」的 0 B 也可能包含長度大於零的稀疏檔案。

`allocated:` 和 `size:` 使用相同的單位與範圍語法。搜尋只列出一般檔案。兩個條件同時使用時須全部符合，`sort:size:desc` 仍依邏輯大小排序。

```sh
agenticos --files search-filtered "$HOME" 'allocated:100MiB..'
agenticos --files search-filtered "$HOME" 'size:1GiB.. allocated:<10MiB'
```

MCP 的 `host_filtered_search` 可在 `query` 填入相同條件，`host_filtered_text_search` 則在 `filter` 填入條件，保留 `query` 給要搜尋的文字。

## 終端機與本機 MCP

找出有執行位元的 Shell 腳本，再查詢其中含有指定文字的檔案。

```sh
agenticos --files search-filtered-json "$HOME" 'perm:executable ext:sh'
agenticos --files search-content-json "$HOME" 'export PATH' --filter 'perm:executable ext:sh'
```

使用本機工具時，將 `path` 設為要搜尋的絕對目錄。`host_filtered_search` 的 `query` 接受上述條件，`host_filtered_text_search` 則用 `filter` 帶入條件、`query` 指定文字、`mode` 選 `literal`。將條件放在檔名片段之前，儲存搜尋後可重複使用。

## 依磁碟配置空間排序

在檔案管理員搜尋結果的工具列，按時間旁的「已配置空間」圖示，先顯示配置空間最大的檔案，再按一次切換為由小到大。視窗寬度至少 310 像素時顯示搜尋排序按鈕。

```sh
agenticos --files search-filtered-json "$HOME" 'kind:file sort:allocated:desc'
agenticos --files --sort allocated:asc search "$HOME" '報表'
```

在 MCP 的 `host_filtered_search` 將排序條件放進 `query`，或在 `host_filtered_text_search` 放進 `filter`。按配置量排序時，JSON 結果會附上 `allocated_bytes`。同值依完整路徑排列，資料夾、符號連結或無法取得配置量的項目排在最後，欄位為 `null`。硬連結可能指向相同資料，請勿將各路徑的數值加總當作可回收空間。

## 在搜尋結果與最近使用的檔案中移動

| 按鍵 | 操作 |
| --- | --- |
| Home、End | 選取第一筆、最後一筆已列出的結果 |
| ↑、↓ | 移動一筆。用滑鼠捲動後若已沒有選取，↑ 從畫面最下方開始，↓ 從最上方開始 |
| Page Up、Page Down | 依目前視窗可見筆數翻頁，盡量保持選取列的位置。到達首尾時停在第一筆或最後一筆 |
| Enter、空白鍵 | 開啟或預覽選取的檔案 |

在文字預覽中，Home 和 End 會移到預覽內容的開頭或結尾。Page Up、Page Down 與畫面上的上下翻頁按鈕會依視窗高度調整翻頁距離，保留部分文字方便接續閱讀。若預覽只載入檔案的一部分，End 只會移到已載入內容的結尾。按 Esc 返回清單。

## 在垃圾桶依移入日期、類型及原始路徑搜尋

開啟檔案管理員的「垃圾桶」，按放大鏡或 Ctrl+F，在 Mac App 可用 ⌘F。選「近 7 天」和「檔案」，輸入欄保留條件，在後面加上「報表」再按搜尋。也可以先輸入檔名或路徑，再點選條件。再按同一項可移除，選別項可替換。視窗較窄時按日期列右箭頭換頁。

| 要找的項目 | 搜尋內容 |
|---|---|
| 近七天移入，檔名或原位置含「報表」的檔案 | `kind:file deleted:last7d 報表` |
| 上週移入的資料夾 | `deleted:lastweek kind:folder` |
| 1 月到 3 月間移入的符號連結 | `kind:link deleted:2026-01-01..2026-03-31` |
| 早於本月移入，原路徑含有空格 | `deleted:<thismonth 專案 A` |
| 找不到移入日期的項目 | `deleted:unknown` |
| 直接搜尋字面文字 kind:file | `text:kind:file` |

`deleted:` 比對垃圾桶記錄的本地移入日期，沿用檔案搜尋的日曆條件與區間語法。日期不明時不會用檔案的修改日期代替。記錄遺失時可能只能以儲存名稱搜尋。`kind:` 支援 file、folder、link、other，符號連結以連結本身分類。日期和類型各限一個，順序不限。

僅開頭的條件有特殊含義，以半形空格分開。第一段普通文字起，剩下的內容連同空格視為一個不分大小寫的片段。若原本要找的文字以 `deleted:`、`kind:` 或 `text:` 起頭，請在前方加 `text:`，例如 `kind:file text:deleted:today`。搜尋不會進入移入垃圾桶的資料夾內部。

```sh
agenticos --files trash-search 'kind:file deleted:last7d 報表' --json
agenticos --local-tool host_trash_search '{"query":"kind:file deleted:last7d 報表","start":"0"}'
agenticos --mcp --allow host_trash_search
```

MCP 呼叫 `host_trash_search` 時使用相同的 query 與 start 字串。每頁最多八筆 JSON，依 next_start 續查，null 表示到底。檔名可能重複，請以 id 區分。deleted_at_local 為 null 代表日期不明。此工具只查詢清單。

桌面的全選、反選和 Shift 範圍選取只涵蓋符合項目。一次最多選 1,024 筆，超限不會套用部分結果。搜尋期間不能「清空垃圾桶」。按搜尋列的叉號可回到完整清單。
