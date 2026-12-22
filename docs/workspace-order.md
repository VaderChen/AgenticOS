# 命名與調整虛擬桌面順序

如果想將工作桌面排在一起，可以一次移動整個桌面。譬如原本有「主控台、時鐘、計算機」三個桌面，將第一個移到第三個位置，順序會變成「時鐘、計算機、主控台」。原本正在操作主控台的人，仍會看到主控台。

## 桌面選單

從左上系統選單開啟「虛擬桌面」。也可以使用快捷鍵。

| 操作 | AgenticOS | Mac App |
| --- | --- | --- |
| 開啟或收起虛擬桌面清單 | Super + Tab 或 Ctrl + Super + G | Control + Command + G |
| 選取另一列 | ↑ 或 ↓ | ↑ 或 ↓ |
| 重新命名選取的桌面 | F2 | F2，部分鍵盤需按住 Fn |
| 將選取的桌面往前或往後移 | Shift + ↑ 或 Shift + ↓ | Shift + ↑ 或 Shift + ↓ |
| 切換到選取的桌面 | Enter | Return |
| 直接切換到某個桌面 | 1 至 8 | 1 至 8 |
| 將焦點視窗搬到某個桌面 | Shift + 1 至 8 | Shift + 1 至 8 |

勾號標示目前使用的桌面，底色標示選取的列。每列可看到該桌面上的應用程式圖示，空間不足時以加號標出剩餘視窗數。視窗標題列右鍵選單中的「移至虛擬桌面」也使用相同圖示。

- 點選列尾的上下箭頭可逐格移動。清單能完整顯示時，也可以按住桌面名稱或圖示拖至另一列，看到插入線後放開。拖到桌面列以外放開可取消本次拖曳。
- 若清單需要捲動，上下滑動會捲動清單。可改用列尾箭頭或鍵盤。只有一個桌面時不顯示重排按鈕。
- 操作會立即生效。要移回原位置，可在仍選取該列時反向移動。按 Esc 返回上層選單，已完成的順序會保留。
- 若在按住時發生其他新增、移除或重新排序操作，放開時會取消那次點按或拖曳。請依最新清單重新選取。

重排會保留每個桌面內的視窗、焦點、置頂、最小化、全螢幕及分隔線，並保留各自的[視窗排列復原紀錄](window-swap.md)。最多八個桌面。桌面順序只在此次工作階段有效。

## 自訂桌面名稱

參考 [Windows 多桌面的命名方式](https://support.microsoft.com/en-gb/windows/experience/configure-multiple-desktops-in-windows)，可以為工作、學習或生活中的不同專案命名。在桌面清單中按該列的鉛筆，或移到該列後按 F2。可直接修改背景桌面，無須切換過去。

- 輸入單行名稱，按 Enter 或「儲存」。按 Esc 或「取消」會放棄編輯。要回復預設名稱，按輸入欄內的清除鍵，再儲存空白欄位。
- 名稱以 UTF-8 編碼，最多 96 個位元組，一般漢字可輸入 32 個。頭尾不留空白，不接受控制字元、換行或方向控制符。
- 系統選單及視窗標題列的「移至虛擬桌面」會顯示編號和自訂名稱。可以重名，數字快捷鍵沿用目前的編號。
- 重排時名稱會跟著原桌面。關閉時視窗併入相鄰桌面，保留接收桌面的名稱。重新建立的桌面使用預設名稱。名稱和排列都只保留在這次桌面工作階段中。
- 編輯期間若新增、關閉、重新排序或更名，視窗會提示清單已變更。可先複製輸入內容，再取消並從新清單選取。

## 終端機

在已解鎖的 AgenticOS 桌面中執行。下列範例假設已有三個虛擬桌面。

```sh
agenticos --windows desktop list
agenticos --windows desktop reorder 3 1
agenticos --windows desktop list --json
```

編號從 1 開始，第二個數字代表移動完成後的位置。相同編號會維持原狀。省略 `--order` 時，指令先讀取當下順序，再向桌面要求變更。若需依據稍早看到的桌面清單操作，請帶入那份清單提供的 `order`。以下使用 jq 讀取 JSON。

```sh
order=$(agenticos --windows desktop list --json | jq -er '.order') &&
agenticos --windows desktop reorder 1 3 --order "$order" --json
```

下例將第二個桌面命名為「專案 A」。第二行會從桌面讀取最新結果。最後一行示範如何以剛讀到的版本為條件，清除同一桌面的自訂名稱。

```sh
agenticos --windows desktop rename 2 '專案 A'
revision=$(agenticos --windows desktop list --json | jq -er '.revision') &&
agenticos --windows desktop rename 2 '' --revision "$revision" --json
```

略過 `--revision` 時，CLI 會先查清單版本再送出一次要求。自動化腳本若已根據清單選好編號，應直接傳入該清單的版本。

## 本機 Agent 與 MCP

### 修改名稱

啟動 `agenticos --mcp --allow desktop_workspaces,desktop_rename_workspace` 後，先用 `desktop_workspaces` 查詢。從清單取得目標的 `number` 與最外層的 `revision`，把編號轉成字串，將版本原樣帶入。以下版本只是格式範例。

```json
{"target":"2","name":"專案 A","revision":"1234567890abcdef00000002"}
```

`desktop_rename_workspace` 與按需載入的同名工具會回傳核對過的清單。目標列的 `name` 是自訂名稱，使用預設名稱時省略。指定 `"name":""` 可清除名稱。清單缺少 `revision` 代表桌面服務尚未支援改名。

建立、關閉、重排或修改名稱都會更新 `revision`。相同名稱重複儲存、單純切換和在已有桌面間移窗不改變版本。收到 `desktop_list_changed` 時要求未執行，請重新確認目標與名稱。若結果為 `outcome_unknown`，先查詢清單，不要直接重送。只有背景開啟權限的 Mac App 對話無權改名。

### 調整順序

1. 在提供 Linux 桌面工具的環境，以 `agenticos --mcp --allow desktop_workspaces,desktop_reorder_workspace` 啟動。也支援加上 `--defer-tools` 按需載入。這兩個工具分別負責查詢與重排。
2. 以空物件呼叫 `desktop_workspaces`，從 `structuredContent` 取得 `current`、`desktops` 和 `order`。若沒有 `order`，表示目前桌面服務未提供重排功能。
3. 呼叫 `desktop_reorder_workspace`，傳入字串參數 `source`、`target` 及原樣複製的 `order`。前兩項為清單中的來源編號和最終編號。工具會核對順序，回覆包含新的 `current`、`desktops` 和 `order`。
4. 若收到 `desktop_order_changed`，桌面已拒絕異動。收到 `outcome_unknown` 時，請先重新查詢，確認狀態後再決定下一步。後續的切換、關閉或移窗操作請一律使用最新編號。

`order` 表示整個桌面清單中每個工作區的身分及順序。兩個空桌面仍有不同身分。即使關閉後又在同一位置新增空桌面，舊順序也無法通過。單純切換目前桌面或更動視窗內容不會使順序失效。若操作依賴特定程式是否開啟，請另核對 `desktops` 中的 `windows` 清單。

Mac App 的對話權限仍沿用原先的背景開啟範圍。只允許背景開啟不會連帶授予重新排序權限。
