# 行李清單

在「應用程式」的「生產力」選擇「行李清單」（`office.packing`）。提供繁體中文、英文、日文和韓文介面。

## 出發前

1. 按「新增旅程」，輸入旅程名稱。可填出發日、隨身限重與託運限重，限重單位為克。可從空白清單開始，或用六種物品的週末範本。範本不預填重量。
2. 按「新增物品」或 Ctrl／⌘ + N。每種物品可填總件數、已裝件數、單件重量、收納位置和備註。可在備註寫下「背包側袋」等具體位置。勾選方框會一次裝完該種物品，取消勾選會歸零。按品名可調整部分件數。
3. 裝箱進度按件計算。「未裝完」也包含部分裝好的物品。按 Ctrl／⌘ + F 可搜尋名稱及備註，按 Enter 套用條件。可配合隨身或託運篩選。「複製本頁清單」只複製目前頁面，包含備註。
4. 每袋顯示整趟旅程所有已知重量的總和。未秤重件數另列，篩選、翻頁與勾選不會改變預估重量。超重依各袋限重分別判斷。尚有未秤的物品時，實際重量可能更高。
5. 旅程選單下方可編輯或複製旅程。複製會保留物品、備註、數量和限重，清空出發日及裝箱進度。可另取名稱及修改日期和限重。若要刪除整趟旅程，先按編輯旅程，再按刪除並確認。刪除無法復原。

## CLI 與本機 MCP

同一帳號的桌面、CLI 和 MCP 共用 `$XDG_DATA_HOME/agenticos/packing.json`，未指定絕對資料路徑時使用 `~/.local/share/agenticos/packing.json`。Mac 主機和虛擬桌面各有自己的帳號和目錄。要操作 Mac App 內的清單，請在該桌面的終端機執行下列指令。

```sh
agenticos --find-tools 'app:行李清單' --limit 12 --json
agenticos --local-tool packing_query '{"request":"{}"}'
printf '%s\n' '{"op":"packing_query","view":"pending"}' | agenticos --packing
agenticos --mcp --allow packing_query
```

以下使用 jq 建立旅程並登記一件已裝的衣物。再次執行會再建立一趟旅程。

```sh
rev=$(echo '{"op":"packing_query"}' | agenticos --packing | jq -r .revision)
jq -nc --arg rev "$rev" '{
  op:"packing_trip_create",revision:$rev,
  trip:{name:"花蓮小旅行",date:"2027-03-06",carry_limit_g:7000},
  items:[{name:"換洗衣物",bag:"checked",quantity:3,packed:1,grams:250}]
}' | agenticos --packing
```

MCP 與 `--local-tool` 使用相同工具名稱。唯一參數 `request` 是 JSON 字串，操作由工具名稱決定，不能另傳 `op`。直接使用 `--packing` 則從標準輸入讀取含 `op` 的 JSON 物件。所有寫入都需要目前的 `revision`。遇到 `packing_changed` 請重新查詢、核對差異後再決定是否寫入。

| 工具 | 參數與效果 |
| --- | --- |
| `packing_query` | 取得所有旅程的基本資料與選定旅程的明細。省略 `trip_id` 時選最新建立的旅程。可用 `view`（all、pending、packed）、`bag`（carry、checked）和 `text` 篩選。每頁七筆。續頁保留條件和版本，帶入 `offset=next_offset`。可用 `anchor_id` 定位物品所在頁。 |
| `packing_trip_create` | `trip` 必填 name。可另填 date、carry_limit_g、checked_limit_g。可選用 `copy_from` 來源旅程 ID，或用 `items` 初始化物品，兩者擇一。 |
| `packing_trip_update` | 傳入 `trip_id` 和 `trip`，只填變更欄位。出發日用 YYYY-MM-DD，空字串清除。 |
| `packing_trip_delete` | 傳入 `trip_id`，移除旅程及所有物品。 |
| `packing_add` | 傳入 `trip_id` 和 `items` 陣列。每筆必填 name，可填 bag、quantity、packed、grams 及 note。預設隨身、一件、未裝、未秤重。 |
| `packing_update` | 傳入 `trip_id`、物品 `id` 和 `item`，只填變更欄位。 |
| `packing_mark` | 傳入 `trip_id` 和 `updates` 陣列，每筆提供 `id` 和 `packed` 絕對件數。整批成功才儲存。 |
| `packing_delete` | 傳入 `trip_id` 和物品 `id`，只移除該種物品。 |

查詢中的 `item_count` 為全程物品種類數，`total` 為篩選結果種類數。`totals` 依 all、carry、checked 分組，提供總件數 quantity、已裝件數 packed、預估總克數 grams、已裝克數 packed_g、未秤件數 unknown 與超重克數 over_g。總超重為各袋超出限重的克數之和。

每個帳號最多 24 趟旅程，每趟 128 種物品。單次新增或勾選 1 到 24 筆，整個請求上限 4096 位元組。名稱最多 120 位元組，備註和搜尋各 240 位元組。總件數 1 到 999，已裝件數從 0 到總件數。重量與限重為 0 到 1,000,000 的整數，0 分別表示未秤重和未設定限重。寫入採用檔案鎖、版本檢查與原子替換。
