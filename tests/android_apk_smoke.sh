#!/bin/sh
# 在隔離、無網路且有 ATL 與 Xvfb 的一般帳號環境使用上游測試樣本。
set -eu
bin=${1:?請指定 agenticos 執行檔}
sample=${2:?請指定已核對來源的測試 APK}
test "$(id -u)" -ne 0
tmp=$(mktemp -d)
cleanup() {
    if [ -n "${app:-}" ]; then kill "$app" 2>/dev/null || true; fi
    if [ -n "${server:-}" ]; then kill "$server" 2>/dev/null || true; fi
    rm -rf "$tmp"
}
trap cleanup EXIT
export HOME="$tmp" XDG_RUNTIME_DIR="$tmp" GDK_BACKEND=x11 GSK_RENDERER=cairo
cp "$sample" "$tmp/Android Sample.APK"
"$bin" --android --set-engine atl
"$bin" --android --status
"$bin" --android --check "$tmp/Android Sample.APK"
printf 'ADB.' > "$tmp/linux.apk"
if "$bin" --android --check "$tmp/linux.apk"; then exit 1; fi
Xvfb -displayfd 1 -screen 0 1024x768x24 -nolisten tcp >"$tmp/display" &
server=$!
for i in $(seq 1 50); do test ! -s "$tmp/display" || break; sleep .1; done
test -s "$tmp/display"
export DISPLAY=":$(cat "$tmp/display")"
"$bin" --android "$tmp/Android Sample.APK" >"$tmp/app.log" 2>&1 &
app=$!
for i in $(seq 1 30); do
    sleep 1
    kill -0 "$app" 2>/dev/null || break
    if xwininfo -root -tree | grep -E '[1-9][0-9]{2,}x[1-9][0-9]{2,}[+-]'; then
        sleep 2
        kill -0 "$app" && exit 0
    fi
done
kill -0 "$app" 2>/dev/null && kill "$app"; wait "$app" || echo "程式結束碼 $?"
app=""
grep -aEi "error|exception|abort|failed|fatal" "$tmp/app.log" | head -16
exit 1
