#!/bin/sh
# 在無網路的暫存容器內，以未使用的家目錄、一般帳號執行。
set -eu
bin=${1:?請指定 agenticos 路徑}
apk=${2:?請指定已核對來源的 APK}
package=${3:?請指定套件名稱}
bundle=${4:?請指定已驗證的 apklayer 執行環境壓縮檔}
test "$(id -u)" != 0
test -r "$bundle"
test -r "$apk"
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY
"$bin" --android --status --json | grep -E '"apklayer_path":"/usr/(local/)?bin/apklayer"'
if "$bin" --android --apklayer "$apk"; then exit 1; fi
export XDG_RUNTIME_DIR="$(mktemp -d)"
export WAYLAND_DISPLAY=wayland-test
export LIBGL_ALWAYS_SOFTWARE=1
weston --backend=headless-backend.so --socket="$WAYLAND_DISPLAY" --idle-time=0 --width=1280 --height=720 >"$XDG_RUNTIME_DIR/weston.log" 2>&1 &
server=$!
cleanup() {
    if test -n "${app:-}"; then kill "$app" 2>/dev/null || true; fi
    kill "$server" 2>/dev/null || true
}
trap cleanup EXIT
for i in $(seq 1 50); do
    test ! -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" || break
    sleep .1
done
test -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" || { cat "$XDG_RUNTIME_DIR/weston.log"; exit 1; }
usage() {
    echo "APKLAYER_USAGE_KiB $1"
    df -kP "$HOME" | tail -1
    du -sk "$HOME"
    for path in "$HOME"/.local/share/apklayer/* "$HOME"/.cache/apklayer "$HOME"/.local/state/apklayer "$HOME"/.local/share/apklayer/apps/"$package"; do
        if test -d "$path"; then du -sk "$path" || true; fi
    done
}
apklayer gpus || true
usage before
setup=0
apklayer setup --bundle "$bundle" || setup=$?
apklayer setup --check || setup=1
usage setup
if test "$setup" -ne 0; then
    echo '執行環境未就緒，僅檢查啟動錯誤，禁止判為成功'
    find "$HOME/.local/state/apklayer" -type f -name '*.log' -exec tail -n 6 {} \; || true
fi
"$bin" --android --check "$apk" --json
APKLAYER_LOGCAT=1 "$bin" --android --apklayer "$apk" >"$XDG_RUNTIME_DIR/run.log" 2>&1 &
app=$!
# 大型 APK 首次轉換可能需要一分鐘以上，記錄驗證結果以區分轉換與顯示故障。
for i in $(seq 1 60); do
    sleep 2
    if test -n "$app" && ! kill -0 "$app" 2>/dev/null; then
        rc=0
        wait "$app" || rc=$?
        app=
        test "$rc" = 0 || break
    fi
    if timeout 3 apklayer screenshot "$package" "$XDG_RUNTIME_DIR/screen.png" >/dev/null 2>&1 && test -s "$XDG_RUNTIME_DIR/screen.png"; then
        # 第一幀可能僅是空白的視窗表面，保留多次延後取樣與應用程式日誌。
        usage installed
        for delay in 4 8 12; do
            sleep "$delay"
            if ! timeout 5 apklayer screenshot "$package" "$XDG_RUNTIME_DIR/late.png" >/dev/null 2>&1 || ! test -s "$XDG_RUNTIME_DIR/late.png"; then
                echo "視窗已消失或無法擷取"
                break 2
            fi
            echo "已取得延後取樣，仍需核對畫面內容"
            base64 -w0 "$XDG_RUNTIME_DIR/late.png"
            echo
        done
        tail -60 "$XDG_RUNTIME_DIR/run.log"
        usage running
        exit "$setup"
    fi
done
usage stopped
tail -60 "$XDG_RUNTIME_DIR/run.log"
state="${XDG_STATE_HOME:-$HOME/.local/state}/apklayer"
if test -d "$state"; then
    find "$state" -type f -name convert.log -exec tail -n 8 {} \;
fi
apklayer status || true
exit 1
