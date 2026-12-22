# 採買清單

在桌面「應用程式」的「生產力」開啟「採買清單」（`office.shopping`）。提供繁體中文、英文、日文與韓文介面。

## 從食譜到結帳

1. 按「新增清單」，填名稱及選填的預算。每份清單使用同一幣別，預算留空表示不設限，填 0 表示零預算。
2. 在「食譜份量換算」開啟「庫存與採買」，填現有量、每包用量及每包價格。按「複製採買清單」，回到本程式按「貼上」，連同第一行欄名貼入。確認預覽後按「儲存」。每包用量會成為規格，包數會成為件數，缺額保留在備註。未指定包裝時，1 至 999 的整數直接當件數，分數或更大的數量會保留在一份的規格裡。
3. 也可逐項新增，或從試算表每行貼一個品名，用 Tab 依序加上件數、規格、預估單價與備註。每次最多 24 項，超過請分批貼上。同名品項會分開保留。匯入只讀取你貼入的文字，不會變更庫存或帳本。
4. 買齊一項就勾選。部分購買時按品名，填已買件數及實付單價。若同一品項有不同成交價，請分成不同列。取消勾選會清空實付單價並把已買件數歸零。「缺單價」可找出尚未填實付的已買件，或尚未填估價的待買件。
5. 用 Ctrl 或 ⌘ 加 N 新增品項，加 F 搜尋品名、規格和備註，按 Enter 套用。勾選方框可用空白鍵切換。「複製本頁清單」會複製本頁所列的品項、單價與備註。清單選單旁的「複製清單」則會建立一份新清單，保留預算和估價，重設採買進度與實付。刪除品項或清單需要再確認，刪除後無法復原。

## 金額與進度

預計合計等於已買實付加上待買估價。原估金額則用所有預定件數和預估單價計算。金額最多 9 位整數與 2 位小數，以定點數計算，免費填 0。單價留空表示未知。譬如兩包雞蛋原估每包 58 元，先買一包花 63 元，原估為 116 元，預計合計為 121 元。若未填實付，預計合計顯示小計 58 元，另有一件未計價。

進度與金額涵蓋整份清單，不受搜尋、篩選與分頁影響。金額欄的 `subtotal` 是已知小計，`unknown` 是缺價件數，有缺價時 `total` 為 `null`。已知小計超過預算時 `over_by` 表示至少超支的金額。預計合計完整而且未超支時才提供 `balance`。

## 桌面、CLI 與本機 MCP

同一帳號共用 `$XDG_DATA_HOME/agenticos/shopping.json`。若 XDG_DATA_HOME 未設為絕對路徑，使用 `~/.local/share/agenticos/shopping.json`。Mac 主機與 Mac App 內的桌面各有獨立目錄。要操作 App 內的清單，請從該桌面執行。

```sh
agenticos --find-tools 'app:採買清單' --limit 12 --json
agenticos --local-tool shopping_query '{"request":"{}"}'
printf '%s\n' '{"op":"shopping_query","view":"pending"}' | agenticos --shopping
```

以下範例使用 jq。每次執行會建立一份清單，接著記錄已買一包雞蛋的實付金額。

```sh
rev=$(printf '%s\n' '{"op":"shopping_query"}' | agenticos --shopping | jq -er .revision)
created=$(jq -nc --arg rev "$rev" '{
  op:"shopping_list_create",revision:$rev,list:{name:"週末早餐",budget:"120"},
  items:[{name:"雞蛋",quantity:2,unit:"6 顆",price:"58"}]
}' | agenticos --shopping)
id=$(printf '%s\n' "$created" | jq -er .list.id)
jq -nc --arg id "$id" '{op:"shopping_query",list_id:$id}' | agenticos --shopping |
  jq -ce '{op:"shopping_mark",revision,list_id:.list.id,updates:[{id:.items[0].id,bought:1,paid_price:"63"}]}' |
  agenticos --shopping
```

MCP 可用 `agenticos --mcp --allow shopping_query` 啟動唯讀服務。授權寫入時只加上需要的工具。每個工具接收名為 `request` 的 JSON 字串，不傳 `op`。直接呼叫 `agenticos --shopping` 則從標準輸入傳 JSON 物件，並以 `op` 指明下列工具名稱。

| 工具 | 參數與用途 |
| --- | --- |
| `shopping_query` | 省略 `list_id` 時選最新清單。可傳 `text` 及 `view`，支援 `all`、`pending`、`bought`、`unpriced`。每頁七項。續頁傳原條件、`revision` 及 `offset=next_offset`。也可用 `anchor_id` 定位品項。 |
| `shopping_list_create` | 傳 `list` 物件，必填 `name`，可填 `budget`。可附 `items` 或 `copy_from` 原清單 ID。 |
| `shopping_list_update` | 傳 `list_id` 和 `list`，只需填有變動的名稱或預算。預算空字串代表清除。 |
| `shopping_add` | 傳 `list_id` 和 `items`。每項必填 `name`，可填 `quantity`、`unit`、`price`、`bought`、`paid_price` 和 `note`。單價與預算用非負十進位字串，件數為 1 至 999 的整數。 |
| `shopping_update` | 傳 `list_id`、品項 `id` 與 `item` 物件。只填要修改的欄位。 |
| `shopping_mark` | 傳 `list_id` 和 `updates`。每筆指定 `id` 和已買總件數 `bought`，可補上 `paid_price`。已買件數為零時清除實付。 |
| `shopping_delete` | 依 `list_id` 和品項 `id` 移除單一品項。 |
| `shopping_list_delete` | 依 `list_id` 刪除整份清單及所有品項。 |

每個帳號可建立 24 份清單，每份最多 128 項。每批新增或標記 1 至 24 項，含操作名稱的請求上限為 4096 位元組。名稱、規格、備註分別限 120、96、240 個 UTF-8 位元組。寫入必須附最近查詢的 `revision`。若回傳 `shopping_changed`，請重新查詢並核對差異。任一筆不合法時整批不寫入。
