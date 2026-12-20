# 磁碟陣列容量

從「應用程式庫」的工具分類開啟。填入單碟容量、單位、顆數和預留碟數。按「新增容量」可加入不同容量的磁碟，各組共用上方單位。按列尾的 × 移除新增的組別。預留碟包含在總數內，不參與容量計算。此工具只計算輸入的數值，不偵測磁碟、不設定熱備援，也不建立陣列。

色帶以全部磁碟容量為分母，依序顯示可用、備援、預留和混搭時未利用的空間。右側百分比為可用空間占原始容量的比例。複製比較表可貼入試算表，僅列符合目前顆數的配置。數值顯示到小數第三位，未扣除格式化或控制器保留空間。

## 計算方式

混搭時用最小參與碟容量作為每顆的採計上限。超過上限的參與碟空間列為未利用。預留碟按完整容量計算，試算要求每顆預留碟至少達到採計上限。請依實際控制器確認支援的配置。

以 N 表示扣除預留碟後的顆數，容量以單碟為單位。這裡採用[標準 RAID 配置](https://docs.redhat.com/en/documentation/Red_Hat_Enterprise_Linux/6/pdf/installation_guide/apcs04)的下列假設。實際控制器可支援的顆數及配置可能不同。

| 等級 | 參與條件 | 可用容量 |
| --- | --- | --- |
| RAID 0 | 至少 2 顆 | N |
| RAID 1 | 至少 2 顆，全部互為鏡像 | 1 |
| RAID 5 | 至少 3 顆 | N − 1 |
| RAID 6 | 至少 4 顆 | N − 2 |
| RAID 10 | 至少 4 顆且為偶數，每兩顆鏡像 | N ÷ 2 |

## CLI 和 MCP

```sh
agenticos --raid-capacity '{"size":"4","unit":"TB","drives":5,"spares":1}'
agenticos --local-tool raid_capacity '{"request":"{\"size\":\"4\",\"unit\":\"TB\",\"drives\":5,\"spares\":1}"}'
```

MCP 的 `raid_capacity` 接受相同的 `request` JSON 字串。單位支援 GB、TB、GiB、TiB。單碟容量使用正數字串，最多九位整數和三位小數。總數為 2 至 128 顆，預留碟預設為 0。

範例有 20 TB 原始容量，預留 4 TB。RAID 5 的 `usable` 為 12 TB，`usable_tib` 約 10.914 TiB，`redundancy` 為 4 TB。`data_drives` 是可用空間折算的等效單碟數。


### 混合容量

在原請求加入 `additional`，最多 15 組。各組的 `drives` 包含該組的 `spares`，可將某組全部預留。所有組別合計最多 128 顆，至少兩顆參與陣列。CLI 和 MCP 使用相同欄位。

```sh
agenticos --raid-capacity '{"size":"4","unit":"TB","drives":5,"spares":1,"additional":[{"size":"8","drives":3,"spares":1}]}'
```

這個配置有 5 顆 4 TB 和 3 顆 8 TB，各預留一顆。原始容量 44 TB，預留 12 TB。其餘 6 顆每顆採計 4 TB（`member_size`），未利用 8 TB（`unused`）。RAID 5 可用 20 TB，備援 4 TB。未加組別時維持原有回傳欄位。

### 分組陣列

頂端的 RAID 50 / 60 選單預設不分組。扣掉預留碟後，選單只提供能平均分配且每組至少三顆的組數。若暫時無法均分，畫面會回到不分組，當原本的組數再次可用時會恢復選擇。按「重設」可清除記憶。複製比較表會一併列出組數與每組顆數。

CLI 和 MCP 都能選填整數 `parity_groups`。計算採用等大分組，所有組都以最小參與碟的容量為基準。輸入的容量批次 `additional` 只用於統計磁碟，和陣列分組無關。設參與碟數為 N，分組數為 G，G 至少為 2，且 N 必須能被 G 整除。配置參考 [IBM Power Systems RAID 技術概覽](https://www.redbooks.ibm.com/redpapers/pdfs/redp5234.pdf#page=24)。

| 等級 | 每組最少顆數 | 可用容量折算單碟數 |
| --- | ---: | ---: |
| RAID 50 | 3 | N − G |
| RAID 60 | 4 | N − 2G |

```sh
agenticos --raid-capacity '{"size":"4","unit":"TB","drives":9,"spares":1,"parity_groups":2}'
```

範例中 8 顆參與碟分成 2 組，每組 4 顆。RAID 50 可用 24 TB，RAID 60 可用 16 TB。這兩列會回傳 `parity_groups` 和 `drives_per_group`。若每組僅三顆，分組結果只列 RAID 50。備援容量是空間估計，實際容錯取決於故障磁碟在各組的分布。

## 從目標容量推算增購數量

在「目標可用容量」輸入需要的空間，單位與單碟容量相同。結果會列出各個目前可用配置的容量缺口與最少增購顆數，複製比較表時也會帶入。留空可回到原本的容量比較。

計算假設新增磁碟的容量等於最小參與碟，原有磁碟、預留顆數和分組數都維持不變。RAID 10 以一對為單位增加，RAID 50 和 60 每次對所有組各加一顆。RAID 1 採全組鏡像，增加同容量磁碟無法提高可用容量。這是容量規劃，實際擴充方式仍須確認設備支援情形。

CLI 與本機 MCP 工具 `raid_capacity` 接受相同的 `target` 正數字串，整數最多 12 位、小數最多 3 位。

```sh
agenticos --raid-capacity '{"unit":"TB","size":"4","drives":9,"spares":1,"parity_groups":2,"target":"25"}'
```

例如這 8 顆參與碟在 RAID 6 與 RAID 50 都可用 24 TB，距離目標各差 1 TB。RAID 6 至少要加 1 顆，RAID 50 須在兩組各加 1 顆。各列的 `meets_target` 表示目前是否達標，`shortfall` 為容量缺口，`additional_drives` 為最少增購顆數。已達標回傳 0，全組鏡像無法達標或含預留碟將超過 128 顆時回傳 `null`。省略 `target` 時維持原回覆格式。
