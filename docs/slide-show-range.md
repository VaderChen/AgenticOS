# 簡報範圍放映

開啟 PPTX 簡報，切換到「檢視」，輸入 `2-5` 後按 Enter 或「範圍放映」，就會從第 2 頁放到第 5 頁。頁碼依原簡報計算，包含起訖兩頁。起頁不得大於末頁，兩頁都必須存在。

方向鍵、Home、End、跳頁和自動換頁都受範圍限制。開啟循環後會從末頁回到起頁。輸入 `3-3` 可固定顯示第 3 頁，並停用自動換頁。按 Esc 退出。這項設定只影響本次放映，不修改檔案，也不影響 F5 和 Shift+F5。

## CLI 和本機 MCP

在已解鎖的桌面開啟簡報，等待載入完成後執行 `agenticos --slide-show range 2 5`。本機 Agent 可呼叫 `desktop_slide_range`，參數為 `{"first":"2","last":"5"}`。

請一併更新桌面、WebView 與編輯器。指令送達只代表桌面已接收請求。編輯器仍會檢查文件類型、載入狀態和實際頁數。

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
