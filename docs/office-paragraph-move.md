# Word 正文段落移動

在 Agentic Office 開啟已儲存的 DOCX。選取要搬移的第一段，將「從此段起算」設為段數。單段請填 1。按「上移」或「下移」後，整組段落會移動一格並保留內部順序。可以連按，也能按「還原順序」取消搬移。更新原檔或另存後，才能改選另一組搬移。

如果已修改文字或格式，請先儲存。搬移前後涵蓋的所有段落都必須是連續正文。遇到表格、分節、欄位、修訂或書籤時會拒絕操作，保留原稿。

## CLI 與本機 MCP

先用 `agenticos --office read /絕對路徑/文件.docx` 或 `office_read` 取得版本和正文 ID。`body/2` 表示第二段。以下範例將第二、三段移到第四、五段位置。原來的第四、五段會移到第二、三段。

```json
{
  "revision": "讀取文件取得的版本",
  "paragraph_move": {"start": 2, "count": 2, "to": 4}
}
```

`start` 和 `to` 都從 1 起算。`to` 指搬移完成後的第一段位置。涵蓋範圍最多一萬段，一次請求只能指定移動或排序其中一項。

將 JSON 傳給 `agenticos --office read 來源路徑 --stdin` 預覽。確認後以 `agenticos --office save 來源路徑 輸出路徑 --stdin` 另存，或用 `agenticos --office update 來源路徑 --stdin` 更新。所有路徑使用絕對路徑。

本機工具 `office_read`、`office_save`、`office_update` 使用同一份 JSON 字串作為 `request`，搭配 `path`，另存時加上 `output`。如果版本已變更，請重新讀取文件並核對段落位置。
