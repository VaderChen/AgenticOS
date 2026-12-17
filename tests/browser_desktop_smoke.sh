#!/bin/sh
# 在隔離的 Linux Chrome 測試映像以一般帳號執行。第二個參數是連結正式桌面與
# window_occlusion_raster.c 的 browser_desktop_smoke 測試程式。測試會連線 Wikipedia，加上 --tabs 另開 Rust 和 MDN。
set -eu
cli=${1:?請指定 agenticos 路徑}
desktop=${2:?請指定測試程式路徑}
log=$(mktemp)
trap 'rm -f "$log"' EXIT
"$desktop" >"$log" &
gui=$!
wait_for() {
    until grep -qx "$1" "$log"; do
        kill -0 "$gui" || { cat "$log"; exit 1; }
        sleep 0.03
    done
}
call() {
    "$cli" --mcp --desktop-agent <<JSON
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"$1","arguments":$2}}
JSON
}
wait_for LOCKED
if "$cli" --browser-status --json; then exit 1; fi
if "$cli" --browser-open https://www.google.com/; then exit 1; fi
wait_for READY
"$cli" --browser-status --json | grep -F '"state":"closed"'
if [ "${3:-}" = --performance ] && "$cli" --browser-performance --json; then exit 1; fi
if [ "${3:-}" = --tabs ]; then
    call desktop_browser_open_tabs '{"urls":"https://en.wikipedia.org/wiki/Web_browser\nhttps://www.rust-lang.org/\nhttps://developer.mozilla.org/en-US/docs/Web/CSS"}' | grep -F '"accepted":true' | grep -F '"accepted_count":3'
else
    call desktop_browser_open '{"url":"https://en.wikipedia.org/wiki/Web_browser"}' | grep -F '"accepted":true'
fi
"$cli" --browser-status --json | grep -E '"state":"(starting|streaming)"'
call desktop_browser_wait '{}' | grep -F '"state":"streaming"' | grep -F '"app":"Chrome"'
wait_for FRAME
call desktop_browser_status '{}' | grep -F '"state":"streaming"' | grep -F '"url_channel":true'
if [ "${3:-}" = --performance ]; then
    sleep 2
    call desktop_browser_performance '{}' | grep -F '"app":"Chrome"' | grep -E '"redraw_notifications":[1-9]' | grep -E '"update_batches":[1-9]' | grep -F '"visible_end":true'
elif [ "${3:-}" = --reload ]; then
    sleep 3
    kill -USR1 "$gui"
    wait_for F5
elif [ "${3:-}" = --middle ]; then
    sleep 4
    kill -USR2 "$gui"
    wait_for MIDDLE
fi
wait "$gui"
cat "$log"
