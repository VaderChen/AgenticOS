#!/bin/sh
# 在獨立的 Linux 桌面帳號執行，使用實際 CLI 和 MCP。
set -eu
/smoke serve &
pid=$!
trap 'touch /tmp/window-done' EXIT
while ! test -f /tmp/window-ready; do kill -0 "$pid"; sleep .05; done
/agenticos --windows list --details --json | grep -Fq '"title":"Test B 安全"'
/agenticos --windows desktop list --json | grep -Fq '"id":"app4"'
/agenticos --windows geometry app3 --json | grep -Fq '"id":"app3"'
if /agenticos --windows focus app5 --json 2>/dev/null; then exit 1; fi
call(){
  /agenticos --mcp --allow "$1" >/tmp/window-reply <<JSON
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"$2","arguments":$3}}
JSON
  tail -1 /tmp/window-reply >/tmp/window-result
  grep -Fq "$4" /tmp/window-result || { cat /tmp/window-result; exit 1; }
}
call desktop_windows desktop_windows '{}' 'studio.example'
call desktop_windows desktop_window_action '{"action":"minimize","id":"app2"}' '"isError":true'
call desktop_window_action desktop_window_action '{"action":"minimize","id":"app2"}' state_verified
grep -Fq '"minimized":true' /tmp/window-result
call desktop_window_action desktop_window_action '{"action":"focus","id":"app4"}' state_verified
grep -Fq '"active":true' /tmp/window-result
call desktop_window_action desktop_window_action '{"action":"focus","id":"app2"}' state_verified
grep -Fq '"minimized":false' /tmp/window-result
touch /tmp/window-done
wait "$pid"
echo '四個 WebView 的視窗資訊、MCP 權限、最小化、還原與焦點通過'
