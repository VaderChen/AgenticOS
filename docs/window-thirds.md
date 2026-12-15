# 視窗三等分排列

在視窗標題列按右鍵，從排列選單挑選位置。直向螢幕可把三個視窗由上到下排列，也可讓一個主視窗占上方兩列，另一個視窗占下方一列。

| 數字鍵 | Ctrl + Super | Ctrl + Super + Shift |
|---|---|---|
| 6 | 左欄 | 上列 |
| 7 | 中欄 | 中列 |
| 8 | 右欄 | 下列 |
| 9 | 左側兩欄 | 上方兩列 |
| 0 | 右側兩欄 | 下方兩列 |

按 Ctrl + Super + ↓ 還原浮動視窗。三等分排列不會改動雙窗並排的分隔線位置。工作區過小時，無法容納視窗的選項會停用。

## 一次排列三個背景視窗

在快速啟動器中依序搜尋同一背景桌面的三個已開啟視窗，每選一個就按 F6 加入群組。按 Shift + F7 或點三個橫條的圖示，依選取順序由上往下排列。按 F7 則由左往右排列。若其中一個視窗放不下，整組維持原狀。

## CLI 與本機 MCP

先以 `agenticos --windows desktop list --json` 或 `desktop_workspaces` 查詢視窗 ID。以下範例使用 1920 × 1200 畫面，Dock 靠右，終端機、時鐘與文字編輯器都已在同一桌面開啟。若底部 Dock 占用太多高度，可將它移到側邊再排列。

```sh
agenticos --windows arrange rows terminal,clock,text-editor --json
agenticos --windows tile terminal top-two-thirds --json
agenticos --windows tile text-editor bottom-third --json
```

第一行將三個視窗分成三列。後兩行將終端機放大到上方兩列，覆蓋原本的時鐘，並將文字編輯器貼齊下列。

本機 MCP 的 `desktop_arrange_group` 接受 `{"layout":"rows","ids":"terminal,clock,text-editor"}`。單窗使用 `desktop_place_window`，例如 `{"id":"terminal","placement":"top-two-thirds"}`。直向位置可選 `top-third`、`middle-third`、`bottom-third`、`top-two-thirds`、`bottom-two-thirds`。排列背景視窗時會保留目前桌面與焦點。
