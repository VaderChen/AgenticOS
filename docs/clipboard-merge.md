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

## 暫停新增記錄

按搜尋框右邊的暫停鍵或 F5，可保留既有項目、釘選、搜尋條件及勾選順序。這時仍可貼上新複製的文字，也能選用或合併舊項目。暫停只影響 AgenticOS 的歷史記錄，一般剪貼簿與主機同步仍依原有設定運作。

- 預設「手動」會等你按繼續鍵或 F5。也可以在底部選 5、15 或 60 分鐘，或按 Shift+F5 輪切。每次選取時長會從當下重新計時。倒數結束就恢復記錄，期間的文字不會補錄。
- 關閉視窗或切換到其他程式後，暫停仍有效。倒數包含系統休眠時間。鎖定螢幕仍會清空歷史記錄及釘選，解鎖後尚未到期的暫停仍然有效。關閉記錄功能會清空清單並取消計時。
- 暫停期間桌面小工具會收起文字預覽。按小工具可開啟清單，仍可在清單中查看歷史內容。

### 用指令與 Agent 切換

在已解鎖的桌面帳號執行下列指令。請先自行在剪貼簿記錄視窗開啟記錄，暫停及恢復指令都不能代為啟用。

```sh
agenticos --clipboard-history pause 15m --json
agenticos --clipboard-history status --json
agenticos --clipboard-history resume
```

省略時長等同 `pause manual`。查詢中的 `enabled` 表示已啟用歷史功能，`recording` 表示目前處於記錄模式。暫停期間 `enabled` 和 `paused` 為 true，`recording` 為 false。`pause` 回傳 `manual`、`5m`、`15m`、`60m` 或未暫停時的 null。`remaining_seconds` 是向上取整的剩餘秒數，沒有倒數時為 null。釘滿 20 筆後仍須取消釘選或移除項目才有空位。

| 本機 MCP 工具 | 引數 | 行為 |
| --- | --- | --- |
| `desktop_clipboard_history_status` | `{}` | 唯讀取得狀態、筆數、釘選數及容量上限 |
| `desktop_pause_clipboard_history` | `{"duration":"15m"}` | 保留現有項目，暫停新增。另可指定 manual、5m 或 60m |
| `desktop_resume_clipboard_history` | `{}` | 立即恢復記錄，未暫停時保持原狀 |

三個工具都不會取得剪貼簿文字、圖像、路徑或搜尋內容。只需要暫停和查看剩餘時間時，可指定 `agenticos --mcp --allow desktop_clipboard_history_status,desktop_pause_clipboard_history`。變更結果未確認時，先用狀態工具核對，避免重送延長期限。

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
