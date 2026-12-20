# 批次變更副檔名

在檔案管理員選取多個項目，按 F2，選「副檔名」。輸入 `txt` 或 `.txt` 後預覽。留空會移除最後一段副檔名。確認新舊名稱後再套用。可按 Ctrl+Z 查看並確認復原，再按 Ctrl+Shift+Z [重做更名](file-rename-redo.md)。

- `notes` 會變成 `notes.txt`，`.env` 會變成 `.env.txt`。
- `report.2026.csv` 會變成 `report.2026.txt`。留空則變成 `report.2026`。
- 目錄、符號連結和其他特殊項目維持原名。變更名稱不會轉換檔案格式。
- 一次輸入一段副檔名，不含空白、斜線或額外的點。若新名稱衝突，須調整選取項目或副檔名後再預覽。

## CLI 與 MCP

以下命令只預覽，不變更檔案。請將目錄和名稱替換成實際項目。

```sh
printf '%s\n' '{"mode":"extension","text":"md","names":["說明.txt","筆記"]}' |
  agenticos --files rename-preview-json "$HOME/Documents"
```

MCP 工具 `host_rename_preview` 接受絕對目錄 `path` 和上述 JSON 字串 `request`。支援 1 至 64 個直接子項目。移除副檔名需明確傳入空字串 `text`。核對結果並取得更名授權後，用同一份參數和預覽回傳的 `token` 呼叫 `host_rename_apply`。若內容或目標位置已變動，重新預覽。需要復原時以目錄和 `undo_id` 呼叫 `host_rename_undo`。

若想在檔名加上建立或修改日期，請參考[依日期批次更名](file-date-rename.md)。
