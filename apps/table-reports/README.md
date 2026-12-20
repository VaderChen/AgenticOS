# 磁碟空間估算與整箱補貨

兩個應用都能貼入試算表的資料列。每列用 Tab 分欄，不含標題。複製表格會保留欄名、列號及總計。資料在本機處理，不會掃描磁碟或寫入庫存。

| 應用 | 套件 | CLI | 本機工具與 MCP |
|---|---|---|---|
| 磁碟空間估算 | `utilities.disk-allocation` | `--disk-allocation` | `disk_allocation` |
| 整箱補貨 | `office.restock` | `--restock` | `restock` |

## 磁碟空間估算

每行依序輸入單檔位元組數和份數。配置單位預設 4096 B，可選 512 B 至 1 MiB 之間的二次方。每個檔案各自進位，再乘上份數。估算不含中繼資料、壓縮、稀疏檔和區塊共用。

```sh
agenticos --disk-allocation '{"rows":"1\t3\n4097\t2","block":4096}'
```

這五份檔案的原始大小合計 8197 B，配置量 28672 B，尾端未使用空間 20475 B。

## 整箱補貨

每行依序輸入現有、在途、目標和每箱件數。同一列使用同一件數單位。每列獨立計算，目標已達成時採購量為零。

```sh
agenticos --restock '{"rows":"5\t2\t20\t6"}'
```

例中缺 13 件，需 3 箱共 18 件，全部到貨後為 25 件。

## Agent 呼叫

兩個工具均以 `request` 傳入上述 JSON 的字串。CLI 亦可從標準輸入讀取。回傳的 `items` 依原輸入順序排列，各欄意義見 `columns`，空白列跳過。最多 128 列，CLI 請求上限 16 KiB，所有數值和合計均須在 0 到 9007199254740991 間，份數和每箱件數必須大於零。

```sh
printf '%s\n' '{"request":"{\"rows\":\"5\\t2\\t20\\t6\"}"}' | agenticos --local-tool restock
```

### 比較磁碟配置單位

在「比較單位」選擇另一個大小，表格下方會顯示新配置量與差額。負值代表節省空間。複製表格會附上兩種配置的總量、尾端空間與差額，單位都是位元組。計算只使用貼入的數值，不掃描或修改磁碟。

`--disk-allocation` 可從標準輸入讀取 `{"rows":"1\t3\n4097\t2","block":4096,"compare_block":512}`。桌面 MCP 的 `disk_allocation` 將相同 JSON 字串放入 `request`。兩種配置單位均支援 512 B 至 1 MiB 的二次方。省略 `compare_block` 時維持原輸出。多步計算可用 `/comparison/delta_bytes` 取差額。
