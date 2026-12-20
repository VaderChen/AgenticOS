# 交換視窗位置

在視窗標題列按右鍵或長按，選「交換視窗位置」。也可按 **Ctrl + Super + X**，Mac App 使用 **Control + Command + X**。用方向鍵選另一個視窗，按 Enter 確認或按 Esc 取消。也可以直接點選目標。

交換時，兩個視窗會互換位置、尺寸和貼齊方式。焦點、置頂狀態、堆疊順序及分隔線保持原樣。只有同一虛擬桌面上已開啟且未最小化的應用程式視窗可以交換。對話框、全螢幕模式或尺寸限制可能使選項無法使用。確認當下若有一邊放不下，兩邊都保留原位。

## 終端機

在 AgenticOS 桌面環境內先列出視窗及桌面編號，再指定兩個不同的 ID。下例將終端機和時鐘互換。

```sh
agenticos --windows list --details --json
agenticos --windows swap terminal clock --json
```

可指定同一個背景桌面上的兩扇視窗，操作時會留在目前桌面。交換後再執行一次，若兩個視窗都沒有移動，便會換回原位。

## 本機 MCP

先以 `desktop_workspaces` 取得實際視窗 ID，再呼叫 `desktop_swap_windows`。直接工具與按需載入的工具使用相同參數。

```json
{"first":"terminal","second":"clock"}
```

成功時，`desktop` 是目標桌面編號，`before` 和 `windows` 分別為交換前後的位置，兩者都按參數順序列出。每列含 `id`、`placement`、`x`、`y`、`width` 和 `height`。兩扇視窗的位置和尺寸都核對成功後，MCP 才會回報 `state_verified`。

若收到 `outcome_unknown`，請先用 `desktop_window_geometry` 分別查詢兩個 ID。直接重送可能把已完成的交換復原。

## 復原與重做視窗排列

在參與上一步排列的視窗標題列按右鍵或長按，選「復原視窗排列」或「重做視窗排列」。也可以先將焦點移到該視窗，再按快捷鍵。

| 操作 | AgenticOS | Mac App |
| --- | --- | --- |
| 復原 | Ctrl + Super + Z | Control + Command + Z |
| 重做 | Ctrl + Super + Y 或 Ctrl + Super + Shift + Z | Control + Command + Y 或 Control + Command + Shift + Z |

一般的 Ctrl + Z 或 Command + Z 仍交給應用程式。視窗排列的操作參考 [Mac 的視窗排列與還原](https://support.apple.com/en-gb/guide/mac-help/mchl9674d0b0/26/mac/26) 和 [Windows 復原與重做快捷鍵](https://support.microsoft.com/en-us/accessibility/windows/keyboard-shortcuts-in-windows)。上表是 AgenticOS 使用的組合。

每個虛擬桌面各保留最近 16 步，包含移動、調整大小、貼齊、最大化、交換、群組排列及移動分隔線。四格排列算一步。調整共用分隔線也算一步，涵蓋跟著移動的最小化視窗。復原或重做保留目前焦點、堆疊、置頂及最小化狀態。若排列時曾展開最小化視窗，復原後它仍會顯示。

復原後做出新排列，會捨棄原本可以重做的後續步驟。位置沒改變時會保留。關閉視窗、替換內容或把視窗移到其他桌面時，復原與重做都只能走到第一筆涉及該視窗的操作之前。工作區尺寸改變會清除排列紀錄，合併桌面會清除兩個相關桌面的紀錄。紀錄只保留在記憶體中，不含視窗內容，桌面重新啟動後不保留。

### 從命令列或本機 MCP 操作

先用 `agenticos --windows list --details --json` 或 `desktop_windows` 確認視窗 ID。下例把終端機與時鐘上下並排，再從時鐘復原整組，最後從終端機重做。

```sh
agenticos --windows pair rows terminal clock --json
agenticos --windows layout-history clock --json
agenticos --windows undo-layout clock --json
agenticos --windows layout-history terminal --json
agenticos --windows redo-layout terminal --json
```

唯讀工具 `desktop_layout_history` 接受 `{"id":"clock"}`。可從同桌面任一已開啟的應用程式視窗查詢。它會回傳桌面編號 `desktop`、上限 `limit` 及兩個方向 `undo`、`redo`。例如剛復原第一步後可能得到以下結果。

```json
{
  "desktop": 1,
  "limit": 16,
  "undo": {"steps": 0, "available": false, "ids": []},
  "redo": {"steps": 1, "available": true, "ids": ["terminal", "clock"]}
}
```

`steps` 是該方向保留的步數。`available` 和 `ids` 只描述下一步。若視窗位置或尺寸限制已改變、正在拖曳或進入全螢幕，即使還有紀錄也可能暫時無法執行。操作前請先確認對應方向的 `available` 為 `true`，並從該方向的 `ids` 選一個 ID。復原和重做使用同一個本機工具 `desktop_window_action`。

```json
{"id":"terminal","action":"redo-layout"}
```

要復原時，把 `action` 改成 `undo-layout`。桌面會在執行前重新核對整組視窗、位置、尺寸及分隔線。任一項不符就保留原位。成功時 MCP 回傳 `execution_state` 為 `state_verified`，`windows` 列出操作後每個視窗的排列、座標及尺寸。請依 `id` 比對。若收到 `outcome_unknown`，先用 `desktop_window_geometry` 查詢各窗位置並重新查詢排列紀錄，避免重送時多走一步。
