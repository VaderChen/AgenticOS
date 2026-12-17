# 簡報範圍放映

開啟 PPTX 簡報，切換到「檢視」，輸入 `2-5` 後按 Enter 或「範圍放映」，就會從第 2 頁放到第 5 頁。頁碼依原簡報計算，包含起訖兩頁。起頁不得大於末頁，兩頁都必須存在。

方向鍵、Home、End、跳頁和自動換頁都受範圍限制。開啟循環後會從末頁回到起頁。輸入 `3-3` 可固定顯示第 3 頁，並停用自動換頁。按 Esc 退出。這項設定只影響本次放映，不修改檔案，也不影響 F5 和 Shift+F5。

## CLI 和本機 MCP

在已解鎖的桌面開啟簡報，等待載入完成後執行 `agenticos --slide-show range 2 5`。本機 Agent 可呼叫 `desktop_slide_range`，參數為 `{"first":"2","last":"5"}`。

請一併更新桌面、WebView 與編輯器。指令送達只代表桌面已接收請求。編輯器仍會檢查文件類型、載入狀態和實際頁數。

## 倒序放映

按 D 或點工具列的向下箭頭，從目前頁開始按頁碼遞減放映。再次按 D 恢復正序。若要從末頁往前播，先按 D，再按 Home。範圍為 2–5 時，Home 前往第 5 頁，End 前往第 2 頁。開啟自動換頁和循環後，從第 2 頁回到第 5 頁。

CLI 使用 `agenticos --slide-show reverse`，MCP 使用 `desktop_slide_show` 的 `{"action":"reverse"}`。重複派送會保持倒序。`ordered` 恢復正序，`shuffle` 切到隨機。切換不改目前頁、原始頁碼、瀏覽歷史或檔案內容。單頁放映時無法切換。

## 雷射筆與暫時留白

放映時按 R 或工具列上的紅點，移動滑鼠就會顯示雷射光點。此時點投影片會停在原頁。可用方向鍵、工具列或跳頁功能翻頁。再按 R 恢復一般指標。雷射光點只在本次放映顯示，不會寫入簡報。

按 W 或逗號切換白屏，按 B 或句點切換黑屏。黑屏和白屏都會暫停自動換頁倒數。再次按相同快捷鍵或點投影片可恢復畫面，倒數會從剩餘時間繼續。若原本已手動暫停，恢復畫面後仍保持暫停。

| 操作 | CLI | 本機 MCP 工具 `desktop_slide_show` 參數 |
|---|---|---|
| 雷射筆 | `agenticos --slide-show laser` | `{"action":"laser"}` |
| 一般指標 | `agenticos --slide-show pointer` | `{"action":"pointer"}` |
| 白屏 | `agenticos --slide-show white` | `{"action":"white"}` |
| 黑屏 | `agenticos --slide-show black` | `{"action":"black"}` |
| 恢復畫面 | `agenticos --slide-show reveal` | `{"action":"reveal"}` |

每個指令指定要進入的狀態。雷射筆指令只切換指標模式，光點位置由滑鼠控制。舊版 WebView 無法接收白屏及兩種指標模式指令。

## 放映時使用螢光筆

按 H 或點選工具列的螢光筆，在投影片上拖曳即可標註。預設為黃色，透明度約 60%。同一筆來回劃過不會加深，放開後再畫一筆可以加深。畫筆和螢光筆各自保留本次放映選取的顏色。標註時暫停自動換頁，按 H 回到一般指標，按 I 切換畫筆。

按 Z 復原本頁最後一筆，按 E 清除本頁所有筆跡。換頁後再回來仍可看到原標註。結束放映時清除，不寫入 PPTX。

| 操作 | CLI | 本機 MCP 工具 `desktop_slide_show` 參數 |
|---|---|---|
| 開啟螢光筆 | `agenticos --slide-show highlighter` | `{"action":"highlighter"}` |
| 復原一筆 | `agenticos --slide-show undoink` | `{"action":"undoink"}` |
| 重做一筆 | `agenticos --slide-show redoink` | `{"action":"redoink"}` |
| 清除本頁 | `agenticos --slide-show clearink` | `{"action":"clearink"}` |

指令只切換工具，筆跡位置由滑鼠或觸控操作決定。桌面會先檢查 WebView 是否支援螢光筆，再派送指令。

## 隨機放映

放映時按 **S** 或工具列的「隨機放映」，目前頁會成為這一輪的第一張。範圍內的其他頁會隨機排列，依序前進時每張只出現一次。開啟循環會沿用同一順序。再按 **S** 就會從目前頁恢復原頁序。只有一張投影片時，這個按鈕會停用。

- 方向鍵和自動換頁都依放映順序前進或後退。Home 和 End 會跳到這一輪的首張和末張。
- 頁碼欄和直接跳頁沿用原始頁碼。瀏覽紀錄依實際看過的順序返回或前進，筆跡仍跟著原投影片。
- 結束放映後會清除隨機順序，不會重新排列簡報檔案。

| 操作 | CLI | 本機 MCP 工具 `desktop_slide_show` 參數 |
|---|---|---|
| 開啟隨機放映 | `agenticos --slide-show shuffle` | `{"action":"shuffle"}` |
| 恢復頁序 | `agenticos --slide-show ordered` | `{"action":"ordered"}` |

重複送出相同設定不會重新洗牌。需要另一組順序時，先恢復頁序，再開啟隨機放映。

放映時按 `Z` 復原、按 `Y` 重做本頁筆跡。切換投影片會保留各頁的紀錄與原本的筆色、螢光筆透明度。畫新的一筆會取消本頁尚未重做的筆跡，按 `E` 會清除本頁筆跡和重做紀錄。

## 放映書籤

放映中按工具列的空心星號或 M，將已顯示的投影片加入書籤。再按一次即可移除。標記第一張後，星號旁會出現下拉選單，可直接選擇原始頁碼。按 N 跳到下一個書籤，Shift+N 跳到上一個，到達首尾會循環。

書籤只在本次放映有效，不寫入簡報。隨機放映時書籤仍按原始頁碼排列，跳轉後可用瀏覽紀錄返回。選擇書籤時自動換頁會暫停。結束放映後再次開啟，書籤清單會清空。

| 操作 | CLI | 本機 MCP 的 `desktop_slide_show` 參數 |
| --- | --- | --- |
| 加入本頁 | `agenticos --slide-show bookmark` | `{"action":"bookmark"}` |
| 移除本頁 | `agenticos --slide-show unbookmark` | `{"action":"unbookmark"}` |
| 下一個書籤 | `agenticos --slide-show nextmark` | `{"action":"nextmark"}` |
| 上一個書籤 | `agenticos --slide-show prevmark` | `{"action":"prevmark"}` |

請等頁面載入完成後再操作。重送加入或移除同一頁的指令不會反轉標記狀態。沒有書籤時，跳轉指令會保留目前頁面。
