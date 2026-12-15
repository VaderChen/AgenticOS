#!/bin/sh
# 在隔離的 Linux 環境以一般帳號執行，需安裝 agenticos 與 agenticos-monitor。
set -eu
root=$(mktemp -d)
trap 'chmod u+rwx "$root/locked"; rm -rf "$root"' EXIT
mkdir -p "$root/locked" "$root/parent/leaf" "$root/.hidden" "$root/link" "$root/data"
touch "$root/data/.keep"
ln -s ../.hidden "$root/link/alias"
chmod 000 "$root/locked"
report=$(agenticos-monitor disk-usage "$root" --empty-dirs --files --json)
case "$report" in
  *'"read_errors":1'*'"empty_directories":{"count":2,'*'"files_count":1'*) ;;
  *) echo "$report"; exit 1;;
esac
for name in .hidden parent/leaf; do
  echo "$report" | grep -Fq "\"name\":\"$name\""
done
agenticos-monitor disk-usage "$root" 1 --empty-dirs | grep -Fq '空資料夾 2 個，列出 1 個'
agenticos-monitor disk-usage "$root/.hidden" --empty-dirs --json | grep -Fq '"count":0,"largest":[]'
if agenticos-monitor disk-usage "$root" --json | grep -q empty_directories; then exit 1; fi
for term in '尋找空資料夾' 'find empty folders' '空のフォルダを検索' '빈 폴더 찾기'; do
  agenticos --find-tools "$term" --limit 1 --json | grep -q directory_empty_folders || { echo "$term"; exit 1; }
done
agenticos --mcp --allow directory_empty_folders <<EOF | tail -1 | grep -Fq '"empty_directories":{"count":2,'
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"directory_empty_folders","arguments":{"path":"$root","limit":"1"}}}
EOF
echo '空資料夾搜尋、筆數上限、權限、連結、四語探索及 MCP 通過'
