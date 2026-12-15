# 檢視 Git 擱置紀錄

在 Git 歷史選擇「擱置」，點選紀錄後可用 Tab 或點選分頁切換工作樹、暫存區，以及擱置時一併保存的未追蹤檔案。這些檢視只讀取資料，不會套用或刪除擱置紀錄。

CLI 可執行 `agenticos --git-history /absolute/path --filter stashes`。MCP 可用 `host_git_history_filter`，將 `filter` 設為 `stashes`。每筆的 `id` 是擱置的工作樹提交，`stash.selector` 是擱置名稱，`stash.base` 和 `stash.index` 分別指向基準和暫存區提交。有保存未追蹤檔案時另有 `stash.untracked`。可將提交識別碼交給 `host_git_commit_changes` 或 `host_git_diff` 檢視變更。
