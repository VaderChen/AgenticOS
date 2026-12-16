# 視窗置頂

要讓參考資料留在其他視窗上方，按標題列圖釘、在標題列右鍵選單選擇置頂，或對目前視窗按 Ctrl + Super + T。再次操作會取消置頂。置頂只在該視窗所屬的虛擬桌面生效。系統對話框仍可顯示在置頂視窗前方。

## 終端機

先列出目前的視窗，依標題、應用程式及桌面編號核對 ID。以下以終端機為例。

```sh
agenticos --windows list --details --json
agenticos --windows pin terminal --json
agenticos --windows unpin terminal --json
```

指令回傳可置頂的視窗清單。依 `id` 找出目標列，`pinned` 為置頂狀態，`minimized` 與 `active` 分別代表最小化及焦點。若省略 `--json`，終端機會列印表格。

## 本機 MCP

用 `desktop_windows` 查閱清單。要修改狀態，將下列參數傳給 `desktop_window_action`。

```json
{"id":"terminal","action":"pin"}
```

以 `unpin` 取消置頂。兩項操作都可重複指定，不會還原最小化的視窗，也不會切換桌面。回傳 `execution_state` 為 `state_verified` 時，已確認 `window.id` 及 `window.pinned` 與要求一致。如果收到 `outcome_unknown`，先重新查閱清單確認狀態。視窗重開後應再次核對 ID 和標題。
