# 行車費用

單程里程以公里計。選取來回只加倍里程，過路費及停車費均填全程總額。單價與費用使用相同幣別。能源用量顯示三位小數，能源費用以未捨入的用量計算至分。分攤時逐人分配剩餘的分，總計與全程費用相符。

```sh
agenticos --trip-cost '{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5"}}'
```

MCP 工具 `trip_cost` 接受相同內容的 `request` JSON 字串。可用 `agenticos --trip-cost --help` 查詢單位和欄位。

## 租車比價

勾選「租車費用」後，兩台車各自輸入租期（1 至 999 天）和日租金。自用車請將四欄留白。不限里程時只填前兩欄。依里程收費時，再填每日含公里和超里程單價。若每公里都計費，每日含公里填 0。

里程額度按全租期合併計算。來回只加倍距離，租期請填實際計費天數。日租金最多兩位小數，每日含公里和超里程單價最多三位小數。超里程費按全程超出的距離一次計算至分。每公里費用、比價差額和分攤金額均包含租金與超里程費。

```sh
agenticos --trip-cost '{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5","rental":{"days":2,"daily":"800","km_per_day":"100","excess_per_km":"3.5"}}}'
```

此例全程 300 公里，B 車租金 1,600 元，超出 100 公里加收 350 元。含電費和過路停車費共 2,260 元，比 A 車多 1,402.50 元。三人分攤後，一人付 753.34 元，兩人各付 753.33 元。

CLI 和 MCP 的 `vehicle` 與 `compare` 都能加入 `rental`。回傳的 `rental` 包含租期 `days`、基本租金 `base`、超出公里數 `excess_km`、超里程費 `overage` 與租車小計 `total`。最外層的 `fees` 仍只列兩車共用的過路費和停車費。

## 電車與充電損耗

電車可選每百公里用電量（`kwh_per_100km`）或每度電可行駛的公里數（`km_per_kwh`）。兩台車可各自選擇單位。若車上顯示的是電池耗電量，在「充電損耗」填入購電量中未存入電池的百分比。若已用充電帳單的度數換算電耗，請留白以免重複計算。

```sh
agenticos --trip-cost '{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_kwh","rate":"6.25","price":"5","charging_loss_pct":"10"}}'
```

此例行駛 300 公里需 48 度電，按 90% 充電效率估算，需購電 53.333 度，損耗 5.333 度。以未捨入的購電量計費，電費 266.67 元，連同過路費和停車費共 336.67 元。三人分攤，一人 112.23 元、兩人各 112.22 元。

CLI 及 MCP 的 `vehicle` 和 `compare` 都能選填 `charging_loss_pct`，限電車，範圍為 0 至 99.99 的十進位字串，最多兩位小數。填入後，`charging` 會列出損耗百分比 `loss_pct`、購電量 `input_kwh` 和損耗度數 `loss_kwh`。原有的 `energy` 仍為行駛用量。

## 用里程表結算

勾選「里程表」，輸入出發及抵達時的累計公里數，最多保留三位小數。出發讀數可以是 0，抵達讀數必須較大。兩次讀數之差就是全程公里數，包含途中繞路。切回單程模式會保留先前的單程公里與來回選項。複製明細會附上起訖讀數。

CLI 與 MCP 以 `odometer` 取代 `km`，省略 `round_trip` 或設為 false。租車里程額度、車輛比較及每人分攤都使用同一段全程距離。

```sh
agenticos --trip-cost '{"odometer":{"start":"12101.125","end":"12401.125"},"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"}}'
```

此例全程 300 公里，耗油 25 公升，費用合計 857.50 元。三人分攤後一人付 285.84 元，另兩人各付 285.83 元。

## 分段里程

單程公里欄可填 `12.5 + 8 + 3.2`，也接受全形加號。每段須大於零，最多三位小數，最多 32 段且合計小於十億公里。勾選來回後，單程 23.7 公里會按全程 47.4 公里計費。若去回程路線不同，請列出全程各段並取消來回。過路費及停車費仍填全程總額。

```sh
agenticos --trip-cost '{"km":"12.5+8+3.2","round_trip":true,"vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"}}'
```

本機工具與 MCP 的 `trip_cost` 使用相同的 request。多段時另回傳 `route.legs_km`、`route.one_way_km` 和 `route.round_trip`。各段相加後才計算能源費、租車超里程費及分攤，避免逐段捨入。

## 自駕與大眾運輸比價

在「生活試算」的「行車費用」勾選「比較大眾運輸」。每人全程票價填一人的全部票款，包括回程。免費票填 0。全員接駁費只填一次，例如共乘計程車的總車資。勾選來回只會加倍自駕里程。票價和接駁費使用同一幣別，各可填兩位小數。

例如 3 人各付 95 元車票，另花 10.01 元接駁，共 295.01 元。兩人各付 98.34 元，一人付 98.33 元。若兩台車全程費用分別是 857.50 元和 310 元，大眾運輸就比 B 車便宜 14.99 元。

```sh
agenticos --trip-cost '{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5"},"transit":{"fare":"95","transfer":"10.01"}}'
```

本機 MCP 的 `trip_cost` 也接受這份請求。選填的 `transit` 物件須含 `fare`，省略 `transfer` 時接駁費為零。回應中的 `transit.best_car` 代表自駕基準，兩車同價時採 A 車（`vehicle`）。`transit.cheaper` 回傳較便宜的方案，與自駕同價時為 `tie`。最外層的 `difference` 和 `cheaper` 仍只比較兩台車。
