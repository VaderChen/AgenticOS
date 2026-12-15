# 在指定應用程式內尋找工具

在工具目錄、`agenticos --find-tools`、本機 Agent 的 `find_tools` 和 `list_tools`，以及延遲載入的 MCP 入口 `agenticos.search`，都能用相同查詢篩選工具。工具是否可用仍取決於目前的系統、桌面狀態與連線權限。

| 想做的事 | 查詢 |
|---|---|
| 查看 JSON 工具的所有操作 | `app:development.json` |
| 找出支援排序選項的操作 | `app:JSON 工具 param:mode=sort` |
| 依用途找工具 | `app:development.json JSON Pointer` |
| 確認特定介面屬於此應用程式 | `app:JSON Tools cli.json_keys` |
| 同時限制命名空間與整組參數 | `cli:app:development.json args:text,mode=sort` |
| 找出簡報放映操作 | `app:Agentic Office 簡報 param:action` |

命名空間放在最前面，應用程式名稱與參數條件可互換順序，最後再加上用途或完整工具 ID。可使用繁中、英文、日文或韓文的完整顯示名稱，名稱含空白時會先比對最長的完整名稱。若有同名套件，請改用套件 ID。

```sh
agenticos --find-tools 'app:JSON 工具 param:mode=sort' --json
agenticos --local-tool desktop.list_tools '{"query":"app:development.json param:text","offset":"0"}'
```

同一次查詢只能指定一個應用程式及一組 `args:`。多個 `param:` 條件必須同時成立。使用 `next_offset` 翻頁時保留原查詢。若查無工具，可先移除用途或參數條件，再檢查套件 ID。Agent 顯示的候選名稱只供查詢，不會因為出現在提示中就開放呼叫。

## 依工具名稱或多語描述搜尋

用 `name:json_*` 找出短名稱以 `json_` 開頭的工具。可省略星號做完整比對，也能用一個星號表示零個以上的字元，如 `name:*_total`、`name:json_*keys`。命名空間另放在最前面，例如 `cli:name:json_* app:JSON 工具 param:mode=sort`。不能只填星號或同時指定兩個名稱條件。

關鍵字也會比對工具描述中的連續中日韓文字，優先採用明確的名稱和用途。新加入的工具可透過描述被搜尋，不需先登錄每一個別名。
