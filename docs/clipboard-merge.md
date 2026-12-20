# 合併剪貼簿記錄

在已解鎖的 AgenticOS 桌面按 Ctrl+Super+V 開啟剪貼簿記錄。記錄預設關閉，開啟後才開始收集文字，鎖定螢幕時清除。可以跨搜尋結果勾選最多 20 筆。

1. 按每列的勾選圖示，或用方向鍵定位後按 F8。列首數字代表合併順序。
2. 按上方的分隔方式按鈕循環切換格式。鍵盤可按 F9 往後切換，Shift+F9 往前切換。
3. 要從最早勾選的項目改成從最後勾選的項目開始，按上下箭頭按鈕或 Shift+F8。清單位置不變，請以列首數字確認順序。
4. 按複製或 Enter 寫入剪貼簿。拖曳已勾選的列分享會使用相同順序與格式，保留原剪貼簿。Esc 取消勾選，關閉視窗後回到換行格式。

合併後的 UTF-8 文字包含分隔字元，合計上限為 16 KiB。超限時數字變紅，保留選取。可以改用「相接」或取消部分勾選。記錄在選取期間有新增、移除或重新排序時會取消選取，以免複製到不同內容。

| 參數 | 分隔方式 | 適合用途 |
| --- | --- | --- |
| `line` | 換行 | 每行一筆 |
| `paragraph` | 兩個換行 | 段落之間空一行 |
| `tab` | Tab | 貼入試算表的不同欄位 |
| `space` | 一個空格 | 合併短句 |
| `comma` | 半形逗號加一個空格 | 一般清單，不處理 CSV 引號 |
| `none` | 直接相接 | 合併分段文字 |

## 本機指令

以下指令開啟已釘選的記錄，預設使用 Tab。省略篩選值會顯示全部記錄。可選 `all`、`pinned`、`unpinned`。若已有勾選，指定分隔方式的請求會失敗並保留原選取。

```sh
agenticos --clipboard-history pinned --separator tab
```

若已經有文字資料，可以直接從標準輸入合併並寫入桌面剪貼簿。此操作會覆寫目前的剪貼簿，已啟用的記錄也會照常收錄。輸入為最多 64 KiB 的 UTF-8 JSON 陣列，包含 1 至 20 個字串。各段的 CRLF 或 CR 會轉成 LF，再加入分隔字元。空結果、過長文字或不支援的控制字元會在寫入前被拒絕。

```sh
printf '%s' '["專案進度","負責人","預計完成日"]' | agenticos --clipboard-text join tab
```

## 本機 MCP

可透過 `agenticos --find-tools '合併剪貼簿記錄'` 搜尋 `desktop_prepare_clipboard_merge`。直接呼叫或透過 `agenticos.call` 延後呼叫時，均需指定 `view` 和 `separator`。

```json
{"name":"desktop_prepare_clipboard_merge","arguments":{"view":"pinned","separator":"tab"}}
```

工具只開啟桌面視窗並指定格式。成功回覆包含 `opened`、`requested_view`、`requested_separator` 和 `copied: false`。不傳回文字，不開啟記錄功能，也不自動勾選或複製。桌面鎖定時拒絕請求。
