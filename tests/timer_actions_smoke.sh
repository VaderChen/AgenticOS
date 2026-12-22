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
start(){
  call desktop_start_timer desktop_start_timer "{\"seconds\":\"$1\",\"title\":\"$2\"}" "$3"
}
control(){
  call desktop_control_timer desktop_control_timer "{\"id\":\"$1\",\"action\":\"$2\"}" "$3"
}
call desktop_timers desktop_start_timer '{"seconds":"30","title":"不可建立"}' '"isError":true'
start 0 無效 not_dispatched
start 90 泡茶 state_verified
if grep -Fq '會議 提醒' /tmp/timer-result; then exit 1; fi
grep -Fq '"id":2' /tmp/timer-result
call desktop_timer_group desktop_timer_group '{"action":"pause-all"}' '"paused":2'
call desktop_timer_group desktop_timer_group '{"action":"reset-paused"}' '"paused":2'
/agenticos --timer reset-paused --json | grep -Fq '"remaining_ms":90000'
/agenticos --timer resume-all --json | grep -Fq '"state":"running"'
call desktop_timer_group desktop_timer_group '{"action":"resume-all"}' '"running":2'
control 1 pause '"state":"paused"'
control 2 pause '"state":"paused"'
/agenticos --timer list --json |grep -F '"state":"paused","title":"泡茶"'
call desktop_control_timer desktop_rename_timer '{"id":"2","title":"不允許"}' '"isError":true'
call desktop_rename_timer desktop_rename_timer '{"id":"2","title":"下午茶"}' state_verified
grep -Fq '"state":"paused"' /tmp/timer-result
grep -Fq '"title":"下午茶"' /tmp/timer-result
call desktop_rename_timer desktop_rename_timer '{"id":"99","title":"不存在"}' desktop_timer_rejected
/agenticos --timer rename 2 泡茶 --json | grep -Fq '"title":"泡茶"'
control 2 add-minute '"duration_seconds":150'
grep -Fq '"state":"paused"' /tmp/timer-result
/agenticos --timer add-minute 2 --json | grep -Fq '"duration_seconds":210'
control 2 subtract-minute '"duration_seconds":150'
grep -Fq '"state":"paused"' /tmp/timer-result
/agenticos --timer subtract-minute 2 --json | grep -Fq '"duration_seconds":90'
control 2 reset '"remaining_ms":90000'
grep -Fq '"state":"paused"' /tmp/timer-result
control 99 reset desktop_timer_rejected
control 2 pause desktop_timer_rejected
control 2 restart desktop_timer_rejected
control 2 resume '"state":"running"'
control 2 add-minute '"duration_seconds":150'
control 2 subtract-minute '"duration_seconds":90'
control 2 subtract-minute '"duration_seconds":30'
control 2 subtract-minute desktop_timer_rejected
control 2 pause '"duration_seconds":30'
control 2 subtract-minute desktop_timer_rejected
control 2 resume '"state":"running"'
grep -Fq '"state":"running"' /tmp/timer-result
control 2 cancel '"removed":true'
control 2 cancel desktop_timer_rejected
start 1 到期 state_verified
sleep 1.2
call desktop_timers desktop_timers '{}' '"state":"finished"'
control 3 add-minute desktop_timer_rejected
control 3 subtract-minute desktop_timer_rejected
/agenticos --timer reset 3 --json | grep -Fq '"remaining_ms":1000'
control 3 resume '"state":"running"'
sleep 1.2
control 3 restart '"state":"running"'
sleep 1.2
call desktop_timer_group desktop_timer_group '{"action":"restart-finished"}' '"running":1'
grep -Fq '"paused":1' /tmp/timer-result
grep -Fq '"finished":0' /tmp/timer-result
sleep 1.2
/agenticos --timer restart-finished --json | grep -Fq '"state":"running"'
sleep 1.2
call desktop_timer_group desktop_timer_group '{"action":"clear-finished"}' '"finished":0'
grep -Fq '"paused":1' /tmp/timer-result
control 3 cancel desktop_timer_rejected
start 86340 上限 state_verified
control 4 add-minute '"duration_seconds":86400'
control 4 add-minute desktop_timer_rejected
control 4 cancel '"removed":true'
control 1 duplicate '"source_id":1'
grep -Fq '"id":5' /tmp/timer-result
grep -Fq '"state":"running"' /tmp/timer-result
grep -Fq '"duration_seconds":4081' /tmp/timer-result
grep -Fq '"title":"會議 提醒"' /tmp/timer-result
/agenticos --timer duplicate 5 --json | grep -Fq '"id":6'
control 5 cancel '"removed":true'
control 6 cancel '"removed":true'
control 5 duplicate desktop_timer_rejected
/agenticos --timer list --json >/tmp/timer-list
grep -Fq '會議 提醒' /tmp/timer-list
if grep -Eq '泡茶|到期|不可建立' /tmp/timer-list; then exit 1; fi
# 常用時間和倒數有不同的寫入權限。修改一格不得洩漏其餘格或其他倒數。
call desktop_timer_presets desktop_save_timer_preset '{"slot":"1","seconds":"1","title":"拒絕"}' '"isError":true'
call desktop_save_timer_preset desktop_start_timer_preset '{"slot":"1"}' '"isError":true'
call desktop_timer_presets desktop_timer_presets '{}' '"duration_seconds":900'
call desktop_save_timer_preset desktop_save_timer_preset '{"slot":"2","seconds":"0","title":""}' not_dispatched
if /agenticos --timer save-preset 0 30 >/dev/null 2>&1; then exit 1; fi
/agenticos --timer save-preset 2 127 '沖茶 保溫' --json |grep -Fq '"custom":true'
call desktop_save_timer_preset desktop_save_timer_preset '{"slot":"4","seconds":"1500","title":"專注"}' state_verified
if grep -Eq '沖茶|會議|timer_id' /tmp/timer-result; then exit 1; fi
call desktop_timer_presets desktop_timer_presets '{}' '沖茶 保溫'
grep -Fq '專注' /tmp/timer-result
call desktop_start_timer_preset desktop_start_timer_preset '{"slot":"2"}' '"timer_id":7'
grep -Fq '沖茶 保溫' /tmp/timer-result
if grep -Eq '專注|會議' /tmp/timer-result; then exit 1; fi
/agenticos --timer start-preset 4 --json |grep -Fq '"timer_id":8'
call desktop_reset_timer_preset desktop_reset_timer_preset '{"slot":"2"}' '"duration_seconds":180'
grep -Fq '"custom":false' /tmp/timer-result
/agenticos --timer reset-preset 4 --json |grep -Fq '"duration_seconds":600'
/agenticos --timer presets --json >/tmp/current-presets
if grep -Eq '專注|沖茶' /tmp/current-presets; then exit 1; fi
/agenticos --timer list --json >/tmp/timer-list
grep -Fq '"id":7,"duration_seconds":127' /tmp/timer-list
grep -Fq '專注' /tmp/timer-list
control 7 cancel '"removed":true'
control 8 cancel '"removed":true'
touch /tmp/clock-timer-done
wait "$pid"
call desktop_start_timer_preset desktop_start_timer_preset '{"slot":"3"}' not_dispatched
start 30 已離線 not_dispatched
echo '計時器 MCP 權限、建立、暫停、繼續、取消、到期重啟與桌面離線驗證通過'
for term in '開始倒數' 'set a timer' 'タイマーを開始' '타이머 시작'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_start_timer || { echo "$term"; exit 1; }
done
for term in '重設計時器' 'reset timer' 'タイマーをリセット' '타이머 초기화' '縮短計時器' 'shorten timer' 'タイマーを短縮' '타이머 단축' '複製計時器' 'duplicate timer' 'タイマーを複製' '타이머 복제' '延長計時器' 'extend timer' 'タイマーを延長' '타이머 연장' '暫停計時器' 'cancel timer' 'タイマーを一時停止' '타이머 취소'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_control_timer || { echo "$term"; exit 1; }
done
echo '四語計時器工具探索通過'

for term in '計時器改名' 'rename timer' 'タイマーの名前を変更' '타이머 이름 변경'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_rename_timer || { echo "$term"; exit 1; }
done

for term in '重設已暫停的計時器' 'reset paused timers' '一時停止中のタイマーをリセット' '일시 정지된 타이머 초기화' '重啟所有已到期計時器' 'restart finished timers' '終了したタイマーをすべて再開' '완료된 타이머 모두 다시 시작'; do
  /agenticos --find-tools "$term" --limit 1 --json | grep -q desktop_timer_group || { echo "$term"; exit 1; }
done

for pair in '查看常用時間:desktop_timer_presets' 'save timer preset:desktop_save_timer_preset' '타이머 프리셋 복원:desktop_reset_timer_preset' 'プリセットタイマーを開始:desktop_start_timer_preset'; do
  /agenticos --find-tools "${pair%:*}" --limit 1 --json |grep -Fq "${pair#*:}" || { echo "$pair";exit 1; }
done
echo '常用時間讀寫、啟動、還原、隔離、離線及四語探索通過'
