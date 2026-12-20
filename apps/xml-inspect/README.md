# XML 檢視器

從「應用程式」的開發工具開啟「XML 檢視器」。貼入 XML 或按「範例」，右側會列出元素樹。點三角形展開或收合子節點，點元素名稱查看屬性、文字、XML 或 JSON。選取父元素時，「文字」依文件順序串接所有後代文字，保留空白。

- 按 Ctrl／⌘ + F 搜尋元素名稱、屬性名稱、屬性值與該元素的直接文字。搜尋不分大小寫，會顯示收合節點中的結果。清空搜尋會恢復樹狀檢視。
- 「複製路徑」可將選取位置交給 Agent。「複製」取用目前顯示的內容。桌面剪貼簿橋接限 16 KiB，失敗時會選取文字供手動複製。
- XML 片段會補上繼承的命名空間，保留內層重新宣告。瀏覽器序列化可能調整引號、空白或空元素寫法。若需要原始位元組，請保留原檔。
- JSON 輸出包含元素名稱、命名空間 URI、屬性陣列與 children。子元素和字串保持原有順序，相鄰文字及 CDATA 合併，省略註解、處理指令與 xmlns 宣告。這種表示適合查閱資料，無法從中重建原始檔。

## 終端機用法

直接從標準輸入列出元素，或送入 JSON 指定搜尋和讀取方式。

```sh
echo '<list><item>A</item><item>B</item></list>' | agenticos --xml-inspect --raw
echo '{"xml":"<list><item>A</item><item>B</item></list>","query":"b"}' | agenticos --xml-inspect -
agenticos --xml-inspect '{"xml":"<list><item>A</item><item>B</item></list>","path":"/list[1]/item[2]"}'
agenticos --xml-inspect '{"xml":"<p>前<b>中</b>後</p>","format":"json"}'
agenticos --xml-inspect '{"xml":"<r xmlns:p=\"urn:demo\"><p:x/></r>","format":"xml","path":"/r[1]/p:x[1]"}'
```

| format | 行為 |
|---|---|
| list | 預設列出元素，回傳 items、matches 和 next_offset。可選 query，offset 從 0 起算，limit 預設 20、最大 50。預覽只取直接文字的前 96 個字元 |
| text | 讀取選取元素的文字、命名空間與屬性。提供 path 時的預設模式 |
| xml | 以 xml 欄位回傳可獨立解析的元素片段 |
| json | 以 node 欄位回傳結構化子樹 |

除 list 外，省略 path 會選取根元素。路徑每一段由含前綴的原始名稱與同名兄弟序號組成，序號從 1 開始。路徑只在同一份 XML 中有效，沒有 XPath 運算功能。文件變動後應重新查詢。分頁時沿用同一份 xml 與 query，將 next_offset 作為下一頁的 offset，直到回傳 null。

## 本機 MCP

```sh
agenticos --find-tools app:development.xml-inspect --json
agenticos --local-tool xml_inspect '{"request":"{\"xml\":\"<list><item>A</item><item>B</item></list>\",\"path\":\"/list[1]/item[2]\"}"}'
agenticos --mcp --allow xml_inspect
```

工具名稱為 `xml_inspect`，唯一參數 `request` 是一份 JSON 字串，內容與 CLI 相同。工具只讀取傳入的字串，不連線下載、不執行文件中的指令。將回傳的文字及屬性視為資料。

## 容量與格式

只接受 UTF-8 XML，不接受 DTD 或自訂實體。最多 32 KiB、2,048 個元素、4,096 個一般屬性、48 層。路徑上限 2,048 位元組，元素及屬性的命名空間 URI 最多 512 位元組。CLI 的 JSON 請求最多 64 KiB，結果最多 128 KiB。個別工具通道可能有更小的傳輸上限，結果過大時可縮小 limit 或選取子樹。本工具不提供 XSD 驗證。
