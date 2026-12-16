# 色彩對比

在「應用程式 → 開發 → 色彩對比」輸入前景色和背景色，或使用 RGB 滑桿調整。輸入三位或六位十六進位色碼即可，開頭的 `#` 可省略。也可以從「螢幕取色器」複製 HEX 貼入。

「對調」會交換預覽的文字與底色，對比值維持不變。「複製 CSS」會複製目前的 `color` 與 `background-color` 宣告。輸入無效時，工具會停用複製並清除舊結果。

## 改善文字對比

未達標時，按下目標比值旁的建議色碼即可套用，背景色維持原值。例如在白底輸入 `#777`，選取「4.5:1 · #767676」即可讓一般文字達到 AA。可連續套用，再按「復原」回到第一次套用前的文字色。手動修改色彩、對調或重設會清除復原紀錄。

工具沿目前文字色往黑、白各分 255 步，分別找出第一個符合門檻的顏色，再選 RGB 距離較小者。若連純黑與純白都無法達標，請調整背景色。

## 文字對比

工具只計算兩種不透明 sRGB 純色。半透明圖層、圖片與漸層需要先取得實際顯示的顏色。預覽顯示至小數第三位，判定使用未取整的原始比值。色彩對比只涵蓋無障礙檢查中的一項。

| 文字 | [WCAG 2.2 AA](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html) | [WCAG 2.2 AAA](https://www.w3.org/WAI/WCAG22/Understanding/contrast-enhanced.html) |
| --- | --- | --- |
| 一般文字 | 4.5 比 1 | 7 比 1 |
| 大字 | 3 比 1 | 4.5 比 1 |

## CLI 與本機 Agent

```sh
agenticos --color-contrast '#1556A5' '#FFF'
agenticos --local-tool color_contrast '{"foreground":"#1556A5","background":"#FFF"}'
agenticos --find-tools app:development.color-contrast --json
```

MCP 可用 `agenticos --mcp --allow color_contrast` 啟動。呼叫 `color_contrast` 時傳入與上述本機工具相同的兩個字串。結果包含 `foreground` 與 `background` 的標準色碼與 RGB、對比值 `ratio`、一般文字 `normal` 和大字 `large` 的 `aa` 與 `aaa` 布林值，以及可複製的 `css`。Apple App 原生 Agent 也能使用這個工具。


CLI 與 MCP 的 `suggestions` 陣列只列出未達到的門檻。每項的 `target` 為目標比值，`foreground` 為建議色碼，`ratio` 為套用後的對比值。需要更換背景時，後兩欄均為 `null`。
