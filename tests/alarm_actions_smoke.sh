#!/bin/sh
# 在隔離的 Linux 測試環境執行。/smoke 為 clock_alarm_smoke.c，/agenticos 為 CLI。
set -eu
find_tool(){
  /agenticos --find-tools "$1" --limit 1 --json | grep -Fq "$2"
}
find_tool 新增鬧鐘 desktop_add_alarm
find_tool 'change alarm time' desktop_edit_alarm
find_tool アラームを停止 desktop_control_alarm
find_tool '알람 설정' desktop_add_alarm
/smoke verify &
pid=$!
trap 'touch /tmp/alarm-smoke-done' EXIT
while ! test -f /tmp/alarm-smoke-ready; do kill -0 "$pid" || exit 1; sleep .1; done
call(){
  /agenticos --mcp --allow "$1" >/tmp/alarm-reply <<EOF
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"$2","arguments":$3}}
EOF
  tail -1 /tmp/alarm-reply > /tmp/alarm-result
  grep -Fq "$4" /tmp/alarm-result || { cat /tmp/alarm-result; exit 1; }
}
control(){
  call desktop_control_alarm desktop_control_alarm "{\"action\":\"$1\",\"id\":\"$2\"}" "$3"
}
args='{"time":"08:30","repeat":"weekends","title":"--json"}'
call desktop_alarms desktop_add_alarm "$args" '"isError":true'
call desktop_add_alarm desktop_add_alarm '{"time":"25:00","repeat":"once","title":"錯誤"}' not_dispatched
touch /tmp/alarm-smoke-locked
call desktop_add_alarm desktop_add_alarm "$args" desktop_alarm_rejected
unlink /tmp/alarm-smoke-locked
call desktop_add_alarm desktop_add_alarm "$args" state_verified
if grep -Fq '早會' /tmp/alarm-result; then exit 1; fi
control disable 5 state_verified
control enable 5 state_verified
control disable 5 state_verified
call desktop_edit_alarm desktop_edit_alarm '{"id":"5","time":"07:10","repeat":"weekdays","title":"平日"}' state_verified
call desktop_add_alarm desktop_add_alarm '{"time":"12:01","repeat":"once","title":"午餐"}' state_verified
control skip 5 desktop_alarm_rejected
control skip 6 desktop_alarm_rejected
control snooze 6 desktop_alarm_rejected
wait_ring(){
  attempts=0
  until /agenticos --alarm list --json | grep -Eq '"ringing":[[:space:]]*true'; do
    attempts=$((attempts+1))
    test "$attempts" -lt 10 || exit 1
    sleep .05
  done
}
touch /tmp/alarm-smoke-ring
wait_ring
control snooze-5 6 state_verified
touch /tmp/alarm-smoke-wake
wait_ring
control snooze-30 6 state_verified
control cancel-snooze 6 state_verified
control cancel-snooze 6 desktop_alarm_rejected
control remove 6 state_verified
control remove 6 desktop_alarm_rejected
/agenticos --alarm list --json | grep -q 平日
call desktop_add_alarm desktop_add_alarm "$args" state_verified
control skip 7 skipped_unix_seconds
control skip 7 desktop_alarm_rejected
/agenticos --alarm unskip 7 --json | grep -q -- '--json'
control unskip 7 desktop_alarm_rejected
control skip 7 state_verified
touch /tmp/alarm-smoke-done
wait "$pid"
/smoke restore
call desktop_add_alarm desktop_add_alarm "$args" not_dispatched
