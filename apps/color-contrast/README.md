# 色彩對比

在「應用程式 → 開發 → 色彩對比」輸入前景色和背景色，或使用 RGB 滑桿調整。輸入三位或六位十六進位色碼即可，開頭的 `#` 可省略。也可以從「螢幕取色器」複製 HEX 貼入。

「對調」會交換預覽的文字與底色，對比值維持不變。「複製 CSS」會複製目前的 `color` 與 `background-color` 宣告。輸入無效時，工具會停用複製並清除舊結果。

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
