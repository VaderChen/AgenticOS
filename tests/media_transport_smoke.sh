#!/bin/sh
# 在隔離的 Linux 桌面測試環境執行，傳入 CLI、桌面測試程式及至少 10 秒的可定位音檔。
set -eu
cli=$1
desktop=$2
track=$3
work=$(mktemp -d)
HOME="$work" "$desktop" live >"$work/ready" &
pid=$!
trap 'kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; rm -f "$work/ready" "$work/.agenticos-media-visual"; rmdir "$work"' EXIT
queue() { "$cli" --media-queue "$@"; }
wait_for_state() {
    state_attempt=0
    while [ "$state_attempt" -lt 60 ]; do
        status=$(queue status --json)
        case "$status" in
            *\"state\":\""$1"\"*) return 0 ;;
            *\"state\":\"failed\"*) break ;;
        esac
        state_attempt=$((state_attempt+1))
        sleep 0.1
    done
    echo "等待 $1 失敗，收到 $status" >&2
    exit 1
}
i=0
until grep -q '^ready$' "$work/ready"; do
    kill -0 "$pid"
    i=$((i+1))
    [ "$i" -lt 100 ] || exit 1
    sleep 0.1
done
# 設定 MEDIA_STARTUP_ROUNDS 可重現剛開始播放就暫停的競態。
round=1
while [ "$round" -lt "${MEDIA_STARTUP_ROUNDS:-1}" ]; do
    queue append "$track"
    wait_for_state playing
    queue toggle
    wait_for_state paused
    queue clear
    wait_for_state idle
    round=$((round+1))
done
queue append "$track"
wait_for_state playing
for mode in on on off off; do
    expected=false
    if [ "$mode" = on ]; then expected=true; fi
    receipt=$(queue fullscreen set "$mode" --json)
    [ "$receipt" = "{\"outcome\":\"acknowledged\",\"fullscreen\":$expected}" ]
    result=$(queue fullscreen "$mode" --json)
    [ "$result" = "{\"fullscreen\":$expected}" ]
    [ "$(queue fullscreen --json)" = "$result" ]
done
wait_for_state playing
echo "重複進出全螢幕與播放狀態確認通過"
queue audio --json
queue visual set both on --json | grep -Fq '"outcome":"acknowledged"'
queue visual set keep off
queue visual --json | grep -Fq '"colors":false'
for style in spectrum waveform cover both; do
    queue visual "$style"
    queue visual --json | grep -Fq "\"visual\":\"$style\""
done
wait_for_state playing
queue toggle
wait_for_state paused
for action in resume resume pause pause; do
    result=$(queue "$action" --json)
    case "$action" in
        resume) expected=playing ;;
        pause) expected=paused ;;
    esac
    echo "$result" | grep -Fq '"outcome":"observed"'
    echo "$result" | grep -Fq "\"state\":\"$expected\""
    wait_for_state "$expected"
done
echo "重複繼續和暫停均維持指定狀態"
wait_for_state paused
wait_position() {
    i=0
    while :; do
        wait_for_state paused
        ms=$(echo "$status" | sed -n 's/.*"position_ms":\([0-9]*\).*/\1/p')
        if [ "$ms" -ge "$(($1-200))" ] && [ "$ms" -le "$(($1+200))" ]; then break; fi
        i=$((i+1))
        [ "$i" -lt 50 ] || { echo "預期 $1 毫秒，收到 $status" >&2; exit 1; }
        sleep 0.1
    done
}
set_speed() {
    queue speed "$1"
    attempt=0
    until [ "$(queue speed --json)" = "{\"speed\":$2}" ]; do
        attempt=$((attempt+1))
        [ "$attempt" -lt 30 ] || { echo "未收到倍速 $2"; exit 1; }
        sleep 0.1
    done
}
for invalid in 0 0.49 1.1 2.5 NaN; do
    if queue speed "$invalid" 2>/dev/null; then exit 1; fi
done
set_speed 0.5 0.5
queue speed 1.25 --json | grep -Fq '"outcome":"observed"'
queue speed --json | grep -Fq '"speed":1.25'
set_speed 2 2.0
wait_for_state paused
queue seek-ms 7000
wait_position 7000
queue append "$track"
queue move 1 2
queue keep-current
wait_position 7000
queue speed --json | grep -Fq '"speed":2.0'
if queue play 2 2>/dev/null; then exit 1; fi
echo "只保留目前項目後仍維持暫停、播放位置及倍速"
queue skip-ms +2000
queue skip-ms 3000
wait_position 12000
queue skip-ms -5000
wait_position 7000
queue skip-ms -10000
wait_position 0
queue seek-percent 50
duration=$(echo "$status" | sed -n 's/.*"duration_ms":\([0-9]*\).*/\1/p')
wait_position "$((duration/2))"
receipt=$(queue seek-percent 25 --json)
echo "$receipt" | grep -Fq '"outcome":"position"'
echo "$receipt" | grep -Fq '"duration_ms":'"$duration"
echo "$receipt" | grep -Fq '"state":"paused"'
wait_position "$((duration/4))"
echo "百分比跳轉回報與片長確認通過 $receipt"
queue seek-ms 7000
wait_position 7000
echo "暫停中連續快轉、倒轉、起點及百分比定位通過"
# 跨過兩次引擎狀態回報，確認暫停後時間軸確實停止。
sleep 0.6
wait_for_state paused
held=$(echo "$status" | sed -n 's/.*"position_ms":\([0-9]*\).*/\1/p')
[ "$held" = "$ms" ] || { echo "暫停位置從 $ms 移至 $held" >&2; exit 1; }
queue resume
queue resume
wait_for_state playing
# 先確認解碼已恢復，再用單調時鐘測量播放速度，排除初始緩衝時間。
position_ms() {
    state_json=$(queue status --json) || return 1
    echo "$state_json" | grep -Fq '"state":"playing"' || return 1
    echo "$state_json" | sed -n 's/.*"position_ms":\([0-9]*\).*/\1/p'
}
clock_ms() { awk '{printf "%.0f", $1*1000}' /proc/uptime; }
resumed=$(clock_ms)
while :; do
    start_ms=$(position_ms)
    now=$(clock_ms)
    [ "$((now-resumed))" -lt 3000 ] || { echo "恢復後進度未前進，停在 $start_ms"; exit 1; }
    [ "$start_ms" -gt 7300 ] && break
    sleep 0.1
done
sleep 2
end_ms=$(position_ms)
elapsed=$(($(clock_ms)-now))
delta=$((end_ms-start_ms))
echo "恢復等待 $((now-resumed)) 毫秒，雙倍速經過 $elapsed 毫秒，播放進度增加 $delta 毫秒"
[ "$((delta*2))" -ge "$((elapsed*3))" ] && [ "$((delta*2))" -le "$((elapsed*5))" ] || exit 1
set_speed 1 1.0
echo "半速、1.25 倍、雙倍速時間軸與還原原速通過"
# 將同一檔案排入兩次，透過編號區分單曲重播與換曲。
queue append "$track"
finish_near_end() {
    queue pause
    wait_for_state paused
    duration=$(echo "$status" | sed -n 's/.*"duration_ms":\([0-9]*\).*/\1/p')
    queue seek-ms "$((duration-900))"
    attempt=0
    while [ "$attempt" -lt 50 ]; do
        wait_for_state paused
        pos=$(echo "$status" | sed -n 's/.*"position_ms":\([0-9]*\).*/\1/p')
        if [ "$pos" -gt "$((duration-1500))" ]; then break; fi
        attempt=$((attempt+1))
        sleep 0.1
    done
    [ "$attempt" -lt 50 ]
    queue resume
}
wait_for_restart() {
    attempt=0
    while [ "$attempt" -lt 70 ]; do
        wait_for_state playing
        pos=$(echo "$status" | sed -n 's/.*"position_ms":\([0-9]*\).*/\1/p')
        if [ "$pos" -gt 0 ] && [ "$pos" -lt 5000 ]; then
            items=$(queue --json)
            echo "$items" | grep -q "\"current\":$1[,}]"
            return
        fi
        attempt=$((attempt+1))
        sleep 0.1
    done
    echo "未從頭重播第 $1 項，收到 $status" >&2
    exit 1
}
queue repeat one
finish_near_end
wait_for_restart 1
queue next
wait_for_state playing
queue repeat all
finish_near_end
wait_for_restart 1
queue repeat off
queue next
wait_for_state playing
finish_near_end
wait_for_state ended
echo "單曲重播、清單循環與曲終停止通過"
queue play 2
wait_for_state playing
queue shuffle on
order=$(queue shuffle --json)
echo "$order" | grep -Fq '"order":[2,1]'
finish_near_end
wait_for_restart 1
queue previous
wait_for_state playing
items=$(queue --json)
echo "$items" | grep -q '"current":2[,}]'
queue shuffle off
echo "隨機播放曲終換曲與回到上一首通過"
queue clear
wait_for_state idle
queue resume --json | grep -Fq '"outcome":"rejected"'
echo "實際解碼、暫停、跳轉、繼續與清空通過"
# 選填第四個參數為雙音軌影片，第一軌 eng 單聲道 44100 Hz，第二軌 jpn 六聲道 48000 Hz。
if [ -n "${4:-}" ]; then
    queue append "$4"
    wait_for_state playing
    wait_track() {
        j=0
        while [ "$j" -lt 50 ]; do
            list=$(queue tracks --json)
            sound=$(queue audio --json)
            if echo "$list" | grep -q "\"current\":$1," &&
               echo "$sound" | grep -q "\"channels\":$2," &&
               echo "$sound" | grep -q "\"sample_rate_hz\":$3,"; then
                echo "$list"
                echo "$sound"
                return 0
            fi
            j=$((j+1))
            sleep 0.1
        done
        echo "$list $sound" >&2
        exit 1
    }
    wait_track 1 1 44100
    echo "$list" | grep -q '"language":"eng"'
    echo "$list" | grep -q '"language":"jpn"'
    if queue track 3 2>/dev/null; then exit 1; fi
    # 第五個參數為 subtitles 時，第四個參數的影片須含預設 chi 及第二軌 eng 字幕。
    if [ "${5:-}" = subtitles ]; then
        wait_subtitle() {
            k=0
            while [ "$k" -lt 50 ]; do
                text=$(queue subtitles --json)
                if echo "$text" | grep -q "\"current\":$1," &&
                   echo "$text" | grep -q '"language":"chi"' &&
                   echo "$text" | grep -q '"language":"eng"'; then
                    echo "$text"
                    return 0
                fi
                k=$((k+1))
                sleep 0.1
            done
            echo "$text" >&2
            exit 1
        }
        wait_subtitle 1
        if queue subtitle 3 2>/dev/null; then exit 1; fi
        queue subtitle 2
        wait_subtitle 2
        wait_track 1 1 44100
    fi
    queue track 2
    wait_track 2 6 48000
    if [ "${5:-}" = subtitles ]; then
        wait_subtitle 2
        queue subtitle off
        wait_subtitle null
        # 先讀完整份清單，以免 grep 提早關閉管線，掩蓋 CLI 的失敗狀態。
        text=$(queue subtitles)
        printf '%s\n' "$text" | grep -q '字幕已關閉'
        queue subtitle 1
        wait_subtitle 1
        wait_track 2 6 48000
    fi
    queue tracks
    queue track 1
    wait_track 1 1 44100
    queue clear
    wait_for_state idle
    list=$(queue tracks --json)
    text=$(queue subtitles --json)
    printf '%s\n' "$list" | grep -Fq '"tracks":[]'
    printf '%s\n' "$text" | grep -Fq '"tracks":[]'
    echo "影片切換音軌及來源資訊同步通過"
fi
