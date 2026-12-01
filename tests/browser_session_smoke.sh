#!/bin/sh
# 在 Chrome 的 Linux 執行環境中模擬顯示連線中斷，檢查瀏覽器仍有時間寫入設定。
set -eu
session=${1:-linux/browser/session}
TEST_DIR=$(mktemp -d)
trap 'rm -rf "$TEST_DIR"' EXIT
REAL_SOCAT=$(command -v socat)
export TEST_DIR REAL_SOCAT HOME="$TEST_DIR/home" PATH="$TEST_DIR/bin:$PATH"
mkdir -p "$TEST_DIR/bin" "$HOME"

cat > "$TEST_DIR/bin/Xtigervnc" <<'DISPLAY'
#!/bin/sh
set -eu
while [ "$1" != -rfbunixpath ]; do shift; done
echo "$$" > "$TEST_DIR/display-pid"
exec "$REAL_SOCAT" -u "UNIX-LISTEN:$2" OPEN:/dev/null
DISPLAY

cat > "$TEST_DIR/bin/matchbox-window-manager" <<'WM'
#!/bin/sh
echo "$$" > "$TEST_DIR/wm-pid"
exec sleep 15
WM

cat > "$TEST_DIR/bin/google-chrome-stable" <<'CHROME'
#!/bin/sh
set -eu
save() {
    sleep 0.2
    kill -0 "$(cat "$TEST_DIR/display-pid")" && kill -0 "$(cat "$TEST_DIR/wm-pid")" || exit 1
    touch "$TEST_DIR/saved"
    exit 0
}
trap save TERM
touch "$TEST_DIR/browser-ready"
while :; do sleep 0.1; done
CHROME

cat > "$TEST_DIR/bin/socat" <<'RELAY'
#!/bin/sh
# 等待視窗及瀏覽器就緒，再讓工作階段觀察到通道已退出。
while [ ! -e "$TEST_DIR/browser-ready" ] || [ ! -e "$TEST_DIR/wm-pid" ]; do sleep 0.1; done
RELAY

chmod 755 "$TEST_DIR/bin/"*
timeout 8 bash "$session"
test -e "$TEST_DIR/saved"
echo '顯示連線中斷後，瀏覽器仍可在 X11 與視窗管理員退出前保存設定。'
