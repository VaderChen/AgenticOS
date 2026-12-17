#!/bin/sh
# 在隔離的 Linux 測試環境執行。/smoke 為 clock_timer_smoke.c，/agenticos 為 CLI。
set -eu
/smoke first &
pid=$!
trap 'touch /tmp/clock-timer-done' EXIT
while ! test -f /tmp/clock-timer-ready; do kill -0 "$pid" || exit 1; sleep .1; done
call(){
  /agenticos --mcp --allow "$1" >/tmp/timer-reply <<EOF
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"$2","arguments":$3}}
EOF
  tail -1 /tmp/timer-reply > /tmp/timer-result
  grep -Fq "$4" /tmp/timer-result || { cat /tmp/timer-result; exit 1; }
}
control(){
  call desktop_control_stopwatch desktop_control_stopwatch "{\"action\":\"$1\"}" "$2"
}
call desktop_stopwatch desktop_control_stopwatch '{"action":"start"}' '"isError":true'
call desktop_stopwatch desktop_stopwatch '{}' '"state":"idle"'
control undo desktop_stopwatch_rejected
control lap desktop_stopwatch_rejected
control start '"state":"running"'
control reset desktop_stopwatch_rejected
control lap '"lap":1'
grep -Fq '"delta_ms":null' /tmp/timer-result
control pause '"state":"paused"'
control lap desktop_stopwatch_rejected
control resume state_verified
control lap '"lap":2'
control pause state_verified
/agenticos --stopwatch --json >/tmp/lap-json
/agenticos --stopwatch --csv >/tmp/lap-totals
delta=$(awk -F, 'NR==2 {prior=$2} NR==3 {print $2-prior}' /tmp/lap-totals)
grep -Fq '"delta_ms":'"$delta," /tmp/lap-json
call desktop_stopwatch desktop_stopwatch '{}' '"delta_ms":'"$delta"
call desktop_stopwatch desktop_stopwatch '{}' '"fastest_laps":'
/agenticos --stopwatch --csv >/tmp/laps
test "$(wc -l </tmp/laps)" -eq 3
control undo '"state":"paused"'
grep -Fq '"delta_ms":null' /tmp/timer-result
/agenticos --stopwatch --csv >/tmp/remaining
head -2 /tmp/laps >/tmp/expected
cmp /tmp/remaining /tmp/expected
control resume state_verified
/agenticos --stopwatch undo --json | grep -Fq '"laps":[]'
control undo desktop_stopwatch_rejected
control lap '"lap":1'
grep -Fq '"delta_ms":null' /tmp/timer-result
control undo '"summary":null'
control pause state_verified
control reset '"state":"idle"'
call desktop_stopwatch desktop_stopwatch '{}' '"laps":[]'
touch /tmp/clock-timer-done
wait "$pid"
control start not_dispatched
for term in '撤銷上次分圈' 'undo last lap' '直前のラップを取り消す' '마지막 랩 취소' '碼表分圈' 'record lap' 'ストップウォッチを開始' '스톱워치 시작'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_control_stopwatch || { echo "$term"; exit 1; }
done
for term in '圈差' 'lap delta' '前周との差' '이전 랩 대비'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_stopwatch || { echo "$term"; exit 1; }
done
echo '碼表權限、分圈、狀態、匯出、離線及四語工具探索通過'
