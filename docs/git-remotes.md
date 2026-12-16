# 查閱遠端追蹤分支

在 Git 的「歷史」中選「遠端」，即可查看上次抓取的分支和最新提交。按 Enter 檢視變更檔案，再選檔案看差異。按 Esc 回到原清單。這些操作只讀取本機紀錄，不會連線、切換分支或變更工作樹。若清單空白，請先確認這個工作樹已抓取遠端分支。

命令列可用 `agenticos --git-history . --filter remotes`。本機 MCP 工具 `host_git_history_filter` 接受工作樹路徑 `path` 和 JSON 字串 `request`，例如 `{"filter":"remotes"}`。

清單保留指向同一提交的不同分支，略過 origin/HEAD 等符號參照。續頁請沿用回傳的 next_start 和 anchor。分支異動導致續頁失效時，請重新讀取第一頁。

## 比較目前分支和上游

在「歷史」中選「領先」可查看目前分支獨有的提交，選「落後」可查看上游獨有的提交。比較使用目前分支設定的上游。遠端追蹤分支只反映上次抓取的狀態。

```sh
agenticos --git-history "$PWD" --filter ahead
agenticos --git-history "$PWD" --filter behind
```

本機 MCP 工具 `host_git_history_filter` 的 `request` 可傳入 `{"filter":"ahead"}` 或 `{"filter":"behind"}`。若沒有可比較的上游，`anchor` 會是 `null`。若有識別碼但清單為空，表示該方向沒有獨有提交。續頁時請沿用相同方向和識別碼，任一端的提交變更後請從第一頁重新讀取。
