#!/bin/sh
# 在隔離的 Linux 測試環境執行。需安裝 TigerVNC、xdotool、xsetroot、xev、stdbuf，
# 並將 agenticos 工作程序放在 /opt/agenticos/agenticos。以 root 執行時需有 agenticos 帳號。
set -eu
verifier=${1:?請指定已建置的原生視窗 smoke 測試程式}
fonts=${2:?請指定桌面字型目錄}
server=$(command -v Xvnc || command -v Xtigervnc)
password_tool=$(command -v vncpasswd || command -v tigervncpasswd)
work=$(mktemp -d)
export DISPLAY=:14
tiger= events= repaint=

stop_workers() {
    for child in ${repaint:-} ${events:-} ${tiger:-}; do
        kill "$child" 2>/dev/null || true
        wait "$child" 2>/dev/null || true
    done
    tiger= events= repaint=
}
trap 'stop_workers; rm -rf "$work"' EXIT
trap 'exit 1' INT TERM
if xdotool getdisplaygeometry >/dev/null 2>&1; then
    echo '測試專用的 X11 顯示器已在使用中。' >&2
    exit 1
fi

for security in None VncAuth; do
    if [ "$security" = VncAuth ]; then
        export AOS_VNC_VIEWER_TEST_PASSWORD=vnc-demo
        printf '%s\n' "$AOS_VNC_VIEWER_TEST_PASSWORD" | "$password_tool" -f >"$work/password"
        set -- -PasswordFile "$work/password"
    else
        unset AOS_VNC_VIEWER_TEST_PASSWORD
        set --
    fi
    "$server" "$DISPLAY" -rfbport 5951 -geometry 320x240 -depth 24 -localhost yes -nolisten tcp \
        -SecurityTypes "$security" -noreset -ac "$@" >"$work/server.log" 2>&1 &
    tiger=$!
    for attempt in $(seq 1 80); do
        if ! kill -0 "$tiger"; then cat "$work/server.log" >&2; exit 1; fi
        if xdotool getdisplaygeometry >/dev/null 2>&1; then break; fi
        sleep 0.05
    done
    xsetroot -solid '#285a82'
    xdotool mousemove 2 2
    stdbuf -oL xev -root >"$work/events.log" 2>&1 &
    events=$!
    sleep 0.15
    (for attempt in $(seq 1 160); do
        if grep -Fq 'keysym 0x61, a' "$work/events.log"; then xsetroot -solid '#348048'; exit; fi
        sleep 0.05
    done; exit 1) &
    repaint=$!
    AOS_VNC_VIEWER_UI_SMOKE=127.0.0.1:5951 "$verifier" "$fonts" || {
        cat "$work/server.log" "$work/events.log" >&2
        exit 1
    }
    for marker in 'keysym 0x61, a' 'button 1,' 'button 3,' 'button 4,' 'button 5,'; do
        if ! grep -Fq "$marker" "$work/events.log"; then cat "$work/events.log" >&2; exit 1; fi
    done
    wait "$repaint"
    repaint=
    printf 'TigerVNC %s 的畫面、增量更新、鍵盤及滑鼠測試通過。\n' "$security"
    stop_workers
done
