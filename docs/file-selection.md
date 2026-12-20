# 在檔案管理員跨頁選取

## 開啟項目與切換分頁

| 快捷鍵 | 動作 |
| --- | --- |
| Ctrl+O、⌘O、⌘↓ | 開啟清單或搜尋結果中選取的單一項目。焦點在側欄時開啟該資料夾 |
| Alt+↑、⌘↑ | 回到上一層資料夾 |
| Ctrl+Enter、⌘Enter | 在新分頁開啟選取的資料夾 |
| Ctrl+Shift+K、⌘⇧K | 在右側複製目前分頁，沿用位置、檢視方式和排序 |
| Ctrl+Shift+1 至 8、⌘⇧1 至 8 | 依位置切換分頁 |
| Ctrl+Shift+9、⌘⇧9 | 切換至最後一個分頁 |

搜尋表單內的 Ctrl+O 仍會開啟已儲存的搜尋。複製分頁不會複製磁碟內容，最多可開啟八個分頁。

## 鍵盤導覽

在資料夾或垃圾桶的內容區，按 **Home** 或 **End** 移到第一項或最後一項。按 **Alt+Home** 回個人資料夾。按 **Page Up** 或 **Page Down** 移動一頁，盡量維持焦點在畫面中的相對位置。方向鍵可跨越清單載入的批次。捲動到原本選取的項目離開畫面後，按向下鍵從畫面第一項開始，向上鍵從畫面最後一項開始。

要連續選取，先點選起點或用方向鍵選取一項，再按住 **Shift** 搭配上下鍵延伸範圍。往回移動會縮小範圍，越過起點後可往反方向延伸。大小圖示也能用左右鍵逐項移動，多選時左側色條標示目前焦點。

**Shift+Home** 和 **Shift+End** 可選到第一項或最後一項，**Shift+Page Up** 和 **Shift+Page Down** 可按頁延伸。範圍依目前排序，包含起點及終點，會取代原有選取，最多 1,024 項。也可按住 Shift 點選終點，再用 Shift 搭配方向鍵微調。

需要逐項勾選並保留多筆選取時，先按 **F8** 進入勾選模式。此時導覽鍵只移動焦點，按 **空白鍵** 才會切換該項目的勾選狀態。

## 依條件選取

在目前資料夾按 **Ctrl+F**，切到「條件」，輸入 `ext:csv size:>0B -glob:*舊版*`，再按「勾選」。這會選取大小大於零的 CSV 檔，排除檔名含有「舊版」的項目。若要包含子資料夾，請改用「搜尋」。

條件可組合使用，語法見[檔案搜尋](file-search.md)。例如 `kind:folder glob:2026*` 可選取名稱以 2026 開頭的資料夾，`kind:link` 可選取符號連結。勾選沿用目前排序與隱藏檔設定，條件最多 1,024 位元組，不接受 `dir:`、`-dir:`、`depth:`、`scope:` 或 `sort:`。符合項目為零會清除勾選。條件無效或超過 1,024 項會保留原選取。

```sh
agenticos --file-selection filter 'ext:csv size:>0B -glob:*舊版*' --json
agenticos --file-selection info --json
agenticos --selected-files --json
```

本機 MCP 工具 `desktop_file_select_filter` 接受 `{"query":"ext:csv size:>0B -glob:*舊版*"}`。若回傳 `pending: true`，請用 `desktop_file_selection` 的 `info` 等待更新完成，再用 `selected_files` 核對實際清單。背景工作期間的數量仍是原有選取。

### 以現有檔案為基準

在一般資料夾選取一個檔案，按 **Ctrl+Shift+E**，或在右鍵選單的「更多操作」中選「選取相同副檔名」。清單、大圖示及小圖示都能使用。

例如選取 `報表.csv` 後，`資料.CSV` 和 `銷售.12.csv` 也會納入。比對最後一個句點後的副檔名，忽略英文字母大小寫。單獨的前導句點不算副檔名。資料夾及符號連結不會被納入。

在「更多操作」中還能依修改日期、檔案大小、類別、主檔名或項目類型選取。

- **選取隱藏項目**（Ctrl+Shift+H）會選取目前資料夾內名稱以句點開頭的項目，包含檔案、資料夾及符號連結，不會進入子目錄。請先用 Ctrl+H 顯示隱藏檔。隱藏項目未顯示時，這項操作無法使用，既有選取保持不變。命令列可用 `agenticos --file-selection hidden --json`，MCP 可呼叫 `desktop_file_selection` 並傳入 `{"action":"hidden"}`。
- **選取今天修改的檔案** 和 **選取昨天修改的檔案** 以裝置當地午夜為界，不需要先選基準檔。只選一般檔案，略過資料夾和符號連結。可用 `agenticos --file-selection today --json` 或 `agenticos --file-selection yesterday --json`。
- **選取本週、上週、本月或上月修改的檔案** 與搜尋共用裝置當地的日曆。每週從星期一開始。本週和本月只算到今天，上週和上月涵蓋完整期間。只選目前資料夾的一般檔案，略過子目錄及符號連結。例如先在檔案管理員的目前分頁開啟下載資料夾，再從終端機執行 `agenticos --file-selection last-month --json`，就能選取上月修改的檔案。
- **選取同日修改的檔案**（Ctrl+Shift+D）以選取檔案的最後修改時間為準，按裝置時區比對年、月、日。即使兩份檔案只相差一秒，只要跨過午夜就會分開。沒有副檔名也能使用。
- **選取較新的檔案** 和 **選取較舊的檔案** 依最後修改時間比較，精度取決於檔案系統。若要找出備份後更新的檔案，可先選取備份檔，再選「選取較新的檔案」。基準檔案和修改時間相同的檔案都會略過。沒有符合項目時會清空選取。
- **選取較大的檔案** 和 **選取較小的檔案** 依位元組數比較，略過基準檔案和其他等大檔案。若沒有符合的檔案，選取會清空。可用 `agenticos --file-selection larger --json` 或 `agenticos --file-selection smaller --json` 操作，MCP 的 `desktop_file_selection` 也接受 `larger`、`smaller`。
- **選取相同大小** 可選取位元組數完全相同的一般檔案，包含無副檔名的檔案。以空檔案為基準，就能找出同一資料夾中的其他空檔案。比對時只讀取中繼資料，大小相同不代表內容相同。
- **選取同類檔案**（Ctrl+Shift+J）依副檔名分類，例如選取 JPG 後也會納入 PNG。未識別的格式只選取相同副檔名。
- **選取相同主檔名**（Ctrl+Shift+B）可將影片、字幕與封面一起選取。例如選取 `旅行.01.mp4` 後會納入 `旅行.01.srt`，但會略過 `旅行.02.srt`。只去掉最後一段副檔名，忽略英文字母大小寫。無副檔名的 `README` 也能與 `README.md` 配對。
- **只選檔案** 與 **只選資料夾** 會排除符號連結。若沒有符合的項目，選取會清空。

操作沿用目前排序與隱藏檔設定，範圍涵蓋這個資料夾的各頁，不進入子資料夾。成功後會取代原選取。超過 1,024 筆時保留原選取並在桌面提示。

## CLI 與本機 MCP

開啟已解鎖桌面的檔案管理員，在目標分頁選取檔案後執行以下指令。

```sh
agenticos --file-selection same-extension --json
agenticos --file-selection info --json
```

本機工具 `desktop_file_selection` 接受一個字串參數 `action`。例如使用 `{"action":"same-day"}` 與執行 `agenticos --file-selection same-day --json` 相同。

| action | 操作 |
|---|---|
| `info` | 查詢目前分頁的勾選模式、已選數量和選取進度 |
| `same-extension` | 選取相同副檔名 |
| `newer`、`older` | 選取修改時間晚於或早於基準檔案的檔案 |
| `this-week`、`last-week` | 選取本週或上週修改的檔案 |
| `this-month`、`last-month` | 選取本月或上月修改的檔案 |
| `today`、`yesterday` | 依本地日期選取今天或昨天修改的檔案 |
| `same-day` | 選取當地修改日期相同的檔案 |
| `same-size` | 選取位元組數相同的檔案 |
| `same-category` | 選取同類檔案 |
| `same-stem` | 選取相同主檔名 |
| `files` | 只選一般檔案 |
| `folders` | 只選資料夾 |
| `all` | 全選 |
| `invert` | 反向選取 |
| `clear` | 清除現有選取 |
| `on`、`off` | 開啟或關閉勾選模式，保留已選項目 |

`pending` 為真時，`selected_count` 仍是原本數量。請保留目前分頁並使用 `info` 查詢，等候 `pending` 轉為假。此時數量反映目前的選取，若操作失敗可能仍是舊值。請勿自動重送反向選取。CLI 原有的 `status`、`on`、`off` 沿用原回覆格式，只有 `selection_mode` 和 `selected_count`。

## 唯讀核對選取清單

使用 `agenticos --selected-files --json` 或獨立的本機 MCP 工具 `selected_files`。只要讀取時，可用 `agenticos --mcp --allow selected_files` 啟動服務。首頁傳入 `{"cursor":""}`。這個工具不會調整勾選，也不會開啟檔案。

每頁最多 32 項。回覆包含資料夾 `directory`、選取總數 `selected_count`、本頁起點 `offset` 和清單 `items`。每筆的 `name` 是檔名，`name_hex` 保留原始位元組。目錄或名稱無法以 UTF-8 表示時，對應文字欄位為 `null`，請使用 `directory_hex` 或 `name_hex`。

將 `next_cursor` 原樣傳給下一次呼叫的 `cursor`，或使用 `agenticos --selected-files '續讀游標' --json`。當 `next_cursor` 為 `null` 即讀取完畢。切換資料夾或變更所選名稱後，請捨棄舊結果並從第一頁讀取。清單反映當下的已選名稱，不會追蹤檔案內容變更。
