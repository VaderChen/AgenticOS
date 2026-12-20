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

## 對齊兩份清單的已配對列

選擇「已配對列」後，兩側同一項目的第 1 筆對第 1 筆，第 2 筆對第 2 筆，直到其中一側沒有剩餘資料。結果依 A 的原始列號排列。點選列號可跳至來源。交換 A、B 可改用另一份清單排序。

「複製結果」只複製比對欄和成對的列號。「複製 A 已配對列」與「複製 B 已配對列」各自複製所有頁面的完整資料列，包含未參與比對的欄位，省略已略過的標題並套用試算表公式防護。依次貼到試算表兩個空白區域的相同起始列，即可並排核對。

```sh
agenticos --compare-lists '{"left":"甲\n乙\n甲","right":"乙\n甲\n甲\n丙","filter":"paired"}'
agenticos --compare-lists --files A.tsv B.tsv '{"left_header":true,"right_header":true,"filter":"paired","include_text":true}'
```

本機 MCP 工具 `compare_lists` 的 `request` 使用相同 JSON 字串。第一例的 `rows` 依序為第 1、2、3 列對第 2、1、3 列。預設只回傳 `left_line` 和 `right_line`，明確設定 `include_text` 才附加 `left_text` 和 `right_text`，兩者為未套用公式防護的原文。`matched` 是配對筆數。依 `next_offset` 翻頁至 null，單頁資料列上限 12 KiB，無法容納一對完整資料時可改查列號。此模式無法搭配差距排序或 `unmatched_side`。

## 依欄位去除重複列

選「去重後保留列」或「去重後排除列」，再選來源 A 或 B。預設每組保留首筆。若清單依時間由早到晚排列，選「保留末筆」就能取出每組最新的資料。程式依原始順序處理，不會另行判斷日期。若只要整理一份清單，另一份可留空。

排除列的「保留列號」會指向同組保留的原始列。兩種列號都可點選。按「複製結果」取得比對欄與列號，按「複製完整列」取得所有頁面的完整資料，不含標題，並為疑似公式的欄位加上單引號。兩者都不會刪除或修改原始資料。

例如下列清單中，甲的第 3 列取代第 1 列。保留列依原始順序為第 2、3 列。

```sh
agenticos --compare-lists '{"left":"甲\t舊\n乙\t現行\n甲\t新","right":"","filter":"retained","source_side":"left","keep":"last"}'
```

CLI 和本機 MCP 的 `compare_lists` 共用相同請求。用 `filter: "discarded"` 查看排除列。必填的 `source_side` 可為 `left` 或 `right`，`keep` 預設為 `first`，也可指定 `last`。兩側仍按各自的比對欄設定檢查輸入，只有指定側參與去重。不支援 `largest_gap_first: true` 或 `unmatched_side`。

`rows` 預設僅含 `line` 與 `kept_line`，兩者都從 1 起算，包含略過的標題與空白列。設定 `include_text: true` 才會附上該列所有欄位的原文 `text`，不含試算表公式防護。用 `next_offset` 翻頁，單頁資料列上限 12 KiB。若只需要筆數，讀取 `matched` 即可。
