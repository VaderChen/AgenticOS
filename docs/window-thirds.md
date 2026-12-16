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

## 雙窗一大一小

在快速啟動器依序搜尋同一背景桌面的兩個已開啟視窗，各按一次 F6。第一個視窗占三分之二，第二個填滿剩餘空間。可點排列圖示或使用下表的按鍵。若任一視窗放不下，整組維持原狀。

| 主視窗位置 | 按鍵 | CLI 與 MCP 版面名稱 |
|---|---|---|
| 左 | Shift + F7 | `left-main` |
| 右 | Shift + F8 | `right-main` |
| 上 | F9 | `top-main` |
| 下 | Shift + F9 | `bottom-main` |

## 一次排列三個背景視窗

在快速啟動器中依序搜尋同一背景桌面的三個已開啟視窗，每選一個就按 F6 加入群組。按 Shift + F7 或點三個橫條的圖示，依選取順序由上往下排列。按 F7 則由左往右排列。若其中一個視窗放不下，整組維持原狀。

## CLI 與本機 MCP

先以 `agenticos --windows desktop list --json` 或 `desktop_workspaces` 查詢視窗 ID。以下範例使用 1920 × 1200 畫面，Dock 靠右，終端機、時鐘與文字編輯器都已在同一桌面開啟。若底部 Dock 占用太多高度，可將它移到側邊再排列。

```sh
agenticos --windows arrange rows terminal,clock,text-editor --json
agenticos --windows arrange left-main terminal,clock --json
```

兩個範例可分開使用。第一行將三個視窗分成三列。第二行讓終端機占左側兩欄，時鐘占右欄。對應的 MCP 呼叫為 `desktop_arrange_group` 搭配 `{"layout":"left-main","ids":"terminal,clock"}`。

本機 MCP 的 `desktop_arrange_group` 接受 `{"layout":"rows","ids":"terminal,clock,text-editor"}`。單窗使用 `desktop_place_window`，例如 `{"id":"terminal","placement":"top-two-thirds"}`。直向位置可選 `top-third`、`middle-third`、`bottom-third`、`top-two-thirds`、`bottom-two-thirds`。排列背景視窗時會保留目前桌面與焦點。
