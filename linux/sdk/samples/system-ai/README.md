# 系統 AI 範例

先在「系統設定 → AI 供應商」完成設定。從「應用程式」匯入並安裝 `system-ai.aosapp`，接著按「請 AI 選擇」。

```javascript
const move = await window.webkit.messageHandlers.gameAI.postMessage(
    board.join("") + "|97,113"
);
```

範例將 15×15 棋盤依列展平，使用 `0` 代表空點、`1` 代表黑棋、`2` 代表白棋。分隔線 `|` 後是以逗號分隔的候選索引，從 0 開始。可在頁面檢查回傳值是否屬於原先的候選集合。

系統服務驗證棋盤與候選位置，使用目前設定的模型完成單次推論。這個介面適用於核對過的內建棋類與原版範例套件。修改範例時可保留原版來測試連線，另用 WebView 範例練習調整 UI。
