# 在檔案管理員跨頁選取

在一般資料夾選取一個檔案，按 **Ctrl+Shift+E**，或在右鍵選單的「更多操作」中選「選取相同副檔名」。清單、大圖示及小圖示都能使用。

例如選取 `報表.csv` 後，`資料.CSV` 和 `銷售.12.csv` 也會納入。比對最後一個句點後的副檔名，忽略英文字母大小寫。單獨的前導句點不算副檔名。資料夾及符號連結不會被納入。

在「更多操作」中還能依檔案大小、類別、主檔名或項目類型選取。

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

本機工具 `desktop_file_selection` 接受一個字串參數 `action`。

| action | 操作 |
|---|---|
| `info` | 查詢目前分頁的勾選模式、已選數量和選取進度 |
| `same-extension` | 選取相同副檔名 |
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
