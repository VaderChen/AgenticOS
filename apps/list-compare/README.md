# 清單核對

把兩份試算表貼到 A 和 B。預設依第一欄比對，若需同時核對訂單和品號，可將欄號設為 `1,2`。B 的欄位順序相反時，在 B 填入 `2,1`。有標題的清單請勾選「略過標題」。

| 篩選 | CLI 與 MCP 的 filter | 用途 |
| --- | --- | --- |
| 共有 | `both` | 兩邊都有，可再檢查筆數 |
| 數量相同 | `equal` | 兩邊筆數相同，包括兩邊都重複的品項 |
| 共有但數量不同 | `both_different` | 排除缺項，專查短少或多出的筆數 |
| 數量不同 | `different` | 包含只在單邊出現的品項 |

例如甲在兩邊各有一筆，乙在 A 有兩筆、B 有一筆，丙只在 A 出現。以下命令只會列出乙。末端的未配對總數仍統計兩份完整清單。

```sh
agenticos --compare-lists '{"left":"甲\n乙\n乙\n丙","right":"甲\n乙","filter":"both_different"}'
agenticos --compare-lists --files A.tsv B.tsv '{"filter":"equal"}'
```

本機 MCP 工具 `compare_lists` 的 `request` 為第一個命令中的 JSON 字串。結果有 `next_offset` 數值時，將它填入下一次請求的 `offset`，並保留原始清單與篩選條件。

## 定位未配對的原始列

選擇「未配對列」會列出兩側筆數不同的項目。相同比對值依各側出現順序逐筆配對，列號欄只顯示未配對的前八筆。點擊列號可在原始清單選取整列。複製結果會沿用此篩選。欄位以外的內容若也需要比對，請把該欄加入比對欄號。

例如 A 有三筆甲、B 有兩筆甲，會先依序配對兩筆，再列出 A 的第三筆。標題和空白列也會計入原始列號。

```sh
agenticos --compare-lists '{"left":"甲\n甲\n甲","right":"甲\n甲","filter":"unmatched"}'
```

MCP 的 `compare_lists` 接受相同 JSON 字串作為 `request`。此篩選會額外回傳每個項目的 `unmatched_lines`，上述範例為 `[[3],[]]`。`lines` 仍列出兩側原始前八個列號，`counts` 為兩側完整筆數。

## 複製完整未配對列

選取「未配對列」後，可分別複製 A 或 B 的未配對資料。按鈕旁的數量包含所有頁面。複製時按來源列號排列，包含未參與比對的欄位，不含已略過的標題。以定位字元分欄，疑似公式的欄位前會加上單引號，方便貼回試算表。

```sh
agenticos --compare-lists --files A.tsv B.tsv '{"left_header":true,"right_header":true,"filter":"unmatched","unmatched_side":"left"}'
```

本機工具與 MCP 的 `compare_lists` 可在 request 使用相同選項。指定 `unmatched_side` 為 `left` 或 `right` 時，結果改為 `rows`，每筆包含原始列號 `line` 和未加公式防護的完整列文字 `text`。只在需要原始欄位時使用，並留意敏感資料。不可同時開啟差距排序。依 `next_offset` 翻頁至 null。單筆序列化超過 12 KiB 時會回報錯誤。
