# 查閱遠端追蹤分支

在 Git 的「歷史」中選「遠端」，即可查看上次抓取的分支和最新提交。按 Enter 檢視變更檔案，再選檔案看差異。按 Esc 回到原清單。這些操作只讀取本機紀錄，不會連線、切換分支或變更工作樹。若清單空白，請先確認這個工作樹已抓取遠端分支。

命令列可用 `agenticos --git-history . --filter remotes`。本機 MCP 工具 `host_git_history_filter` 接受工作樹路徑 `path` 和 JSON 字串 `request`，例如 `{"filter":"remotes"}`。

清單保留指向同一提交的不同分支，略過 origin/HEAD 等符號參照。續頁請沿用回傳的 next_start 和 anchor。分支異動導致續頁失效時，請重新讀取第一頁。
