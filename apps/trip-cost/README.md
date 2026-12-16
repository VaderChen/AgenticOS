# 行車費用

單程里程以公里計。選取來回只加倍里程，過路費及停車費均填全程總額。單價與費用使用相同幣別。能源用量顯示三位小數，能源費用以未捨入的用量計算至分。分攤時逐人分配剩餘的分，總計與全程費用相符。

```sh
agenticos --trip-cost '{"km":"150","round_trip":true,"people":3,"tolls":"50","parking":"20","vehicle":{"unit":"km_per_l","rate":"12","price":"31.5"},"compare":{"unit":"kwh_per_100km","rate":"16","price":"5"}}'
```

MCP 工具 `trip_cost` 接受相同內容的 `request` JSON 字串。可用 `agenticos --trip-cost --help` 查詢單位和欄位。
