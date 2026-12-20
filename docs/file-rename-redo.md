# 復原與重做更名

在檔案管理員開啟原來的資料夾。按下快捷鍵，或開啟檔案選單中的「更多操作」選擇動作。確認視窗會顯示資料夾和項目數，預設選取「取消」。用 Tab 切換到執行按鈕，再按 Enter 確認。

| 動作 | Mac | 其他鍵盤 |
| --- | --- | --- |
| 更名選取的項目 | F2 | F2 |
| 復原更名 | ⌘Z | Ctrl+Z |
| 重做更名 | ⌘⇧Z | Ctrl+Shift+Z 或 Ctrl+Y |

每個資料夾保留最近一批已記錄的更名。復原後可以重做，重做後可以再次復原。單一檔案和批次更名共用紀錄。在同一資料夾成功記錄另一筆更名會取代前一筆。每個帳號最多保留 16 個資料夾的紀錄，合計上限 4 MiB。

若這次把 `一月.csv` 和 `二月.csv` 改成 `完成-一月.csv` 和 `完成-二月.csv`，復原後就能在這個資料夾重做。若其他人已建立 `完成-二月.csv`，檢查會攔下整批。先確認衝突檔案的用途並處理名稱衝突，再查詢一次。

## 命令列

可先用唯讀命令查看目前能做的操作。沒有對應紀錄的方向會回傳 `id: null`。

```sh
agenticos --files rename-undo-status "$HOME/Documents" --json
agenticos --files rename-redo-status "$HOME/Documents" --json
```

| 欄位 | 意義 |
| --- | --- |
| `id` | 目前操作的識別碼。完成後會換新碼，先前的代碼不能重用 |
| `ready` | 可執行的項目數，含同批能先讓出名稱的項目 |
| `occupied` | 目標名稱遭占用或被連帶阻擋的項目數 |
| `changed` | 檔案身分、內容屬性或目錄身分已改變的項目數 |

確認方向、目錄和筆數，且 `occupied`、`changed` 均為零，再執行對應命令。下列變數分別代表各次查詢提供的識別碼，請按要執行的方向選擇一行。

```sh
agenticos --files rename-undo "$HOME/Documents" "$undo_id"
agenticos --files rename-redo "$HOME/Documents" "$redo_id"
```

程式可用 `rename-undo-json` 或 `rename-redo-json` 取得結構化結果。執行前會再次核對整批，逐項禁止覆寫。執行途中仍可能發生權限或檔案異動。此時已完成的部分會保留，請查看 `remaining` 與 `error`，再查詢同方向狀態。完成這批後才會開放反向操作。

## 本機 Agent

桌面、CLI 與 MCP 使用相同桌面帳號時共用更名紀錄。工具需要資料夾的絕對路徑。僅查看狀態時可限制連線只提供兩個查詢工具。

```sh
agenticos --mcp --allow host_rename_undo_status,host_rename_redo_status
```

| MCP 工具 | 參數 | 結果 |
| --- | --- | --- |
| `host_rename_undo_status` | `path` | 復原識別碼與筆數 |
| `host_rename_undo` | `path`、`undo_id` | `restored`、`remaining`、`error` |
| `host_rename_redo_status` | `path` | 重做識別碼與筆數 |
| `host_rename_redo` | `path`、`redo_id` | `redone`、`remaining`、`error` |

執行寫入前須有使用者授權，並在該連線開放相應工具。切換方向後，重新查詢相反方向的 `id`。需要查詢操作鍵時，可用 `find_keyboard_shortcuts` 搜尋 `file-redo-rename`。
