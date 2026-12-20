# 依日期批次更名

在檔案管理員選取多個項目，按 F2，選「加入日期」。選擇修改時間或建立時間，再選日期格式、位置及分隔符號。「預覽名稱」會列出每個項目的原名與新名。確認後按「更名」。按 Ctrl+Z 或 ⌘Z 可以檢查並復原已記錄的更名。[重做更名](file-rename-redo.md)會沿用當初產生的檔名，即使時區已改變也不會重新換算日期。

下表以檔案 `會議.v2.txt` 的本機修改時間 2024 年 2 月 29 日 22 時 07 分 08 秒為例。

| 格式 | 位置 | 分隔符號 | 新名稱 |
| --- | --- | --- | --- |
| `iso` | 名稱前方 | `-` | `2024-02-29-會議.v2.txt` |
| `compact` | 名稱後方 | 無 | `會議.v220240229.txt` |
| `datetime` | 名稱後方 | `_` | `會議.v2_2024-02-29_220708.txt` |

只修改一般檔案的名稱，保留最後一段副檔名。單一點檔名如 `.env` 會保留完整名稱。名稱前方加入日期時，原本以點開頭的隱藏檔可能變成可見檔案。目錄和符號連結維持原名。在指定位置已有相同日期和分隔符號時，不會重複加入。其他日期會保留。

使用檔案系統的時間，按執行更名的系統時區換算。建立日期無法取得時會顯示「無法取得日期」。可排除該項或改選修改時間。名稱衝突、過長或日期無法取得時，必須處理後重新預覽。

## 命令列和本機 Agent

下列命令只預覽。目錄需為絕對路徑。

```sh
agenticos --files rename-preview "$HOME/Documents" date modified iso before - 會議.v2.txt
printf '%s\n' '{"mode":"date","source":"modified","format":"iso","position":"before","names":["會議.v2.txt"]}' |
  agenticos --files rename-preview-json "$HOME/Documents"
```

MCP 的 `host_rename_preview` 接受目錄 `path` 與上方 JSON 編碼的字串 `request`。每次提供 1 至 64 個直接子項名稱。`source` 可填 `modified` 或 `created`，`format` 依上表選擇，`position` 為 `before` 或 `after`。`separator` 預設為 `-`，明確給空字串表示不加入分隔符號。日期模式不使用 `text`。

若有 `date_unavailable` 等阻擋項目，或沒有任何變更，`token` 為空值。取得更名授權後，使用同一份請求、路徑和預覽的 `token` 呼叫 `host_rename_apply`。每一筆均禁止覆寫，若期間有其他程序異動，請核對 `failures` 與 `recorded`。用 `host_rename_undo_status` 確認可復原項目，再用 `host_rename_undo` 搭配 `path` 與 `undo_id` 復原。
