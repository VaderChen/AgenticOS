#!/bin/sh
# 模擬 DRM 裝置選擇及顯示連線中斷，檢查軟體回退和設定檔寫入。
set -eu
session=${1:-linux/browser/session}
TEST_DIR=$(mktemp -d)
trap 'rm -rf "$TEST_DIR"' EXIT
REAL_SOCAT=$(command -v socat)
export TEST_DIR REAL_SOCAT HOME="$TEST_DIR/home" PATH="$TEST_DIR/bin:$PATH"
mkdir -p "$TEST_DIR/bin" "$TEST_DIR/drm" "$HOME"
sed -e '/^export PATH=/d' -e "s|/dev/dri/|$TEST_DIR/drm/|g" "$session" > "$TEST_DIR/session"

cat > "$TEST_DIR/bin/Xtigervnc" <<'DISPLAY'
#!/bin/sh
set -eu
node=default socket=''
while [ "$#" -gt 0 ]; do
    case "$1" in
        -rendernode) node=$2; shift ;;
        -rfbunixpath) socket=$2; shift ;;
    esac
    shift
done
printf '%s\n' "${node##*/}" >> "$TEST_DIR/display-nodes"
[ -S "$socket" ] && exit 1
echo "$$" > "$TEST_DIR/display-pid"
exec "$REAL_SOCAT" -u "UNIX-LISTEN:$socket" OPEN:/dev/null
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
printf '%s\n' "$@" > "$TEST_DIR/chrome-args"
touch "$TEST_DIR/browser-ready"
while :; do sleep 0.1; done
CHROME

cat > "$TEST_DIR/bin/socat" <<'RELAY'
#!/bin/sh
# 等待視窗及瀏覽器就緒，再讓工作階段觀察到通道已退出。
while [ ! -e "$TEST_DIR/browser-ready" ] || [ ! -e "$TEST_DIR/wm-pid" ]; do sleep 0.1; done
RELAY

cat > "$TEST_DIR/bin/agenticos-x11-dri3" <<'DRI3'
#!/bin/sh
test "${1##*/}" = "${TEST_DRI3_NODE:-}"
DRI3

chmod 755 "$TEST_DIR/bin/"*
run_session() {
    rm -f "$TEST_DIR/saved" "$TEST_DIR/browser-ready" "$TEST_DIR/wm-pid" "$TEST_DIR/display-nodes"
    timeout 8 bash "$TEST_DIR/session"
    test -e "$TEST_DIR/saved"
}

# 只將測試程序的裝置路徑指向測試目錄，並用現有字元裝置模擬可讀寫的節點。
ln -s /dev/null "$TEST_DIR/drm/renderD128"
ln -s /dev/null "$TEST_DIR/drm/renderD129"
prefs="$HOME/.config/agenticos-chrome/Default/Preferences"
mkdir -p "$(dirname "$prefs")"
echo '{"intl":{"selected_languages":"en-US,en"},"custom":42}' > "$prefs"
TEST_DRI3_NODE=renderD129 run_session
grep -Fxq 'https://www.google.com/' "$TEST_DIR/chrome-args"
perl -MJSON::PP -0777 -e '
    my $p=decode_json(<>);
    die unless $p->{custom} == 42 && $p->{homepage} eq "https://www.google.com/" && !$p->{homepage_is_newtabpage};
    die unless $p->{intl}->{selected_languages} eq $p->{intl}->{accept_languages} &&
        split(/,/, $p->{intl}->{selected_languages}) >= 12;
' "$prefs"
echo '{"intl":{"selected_languages":"en-US,en"}}' > "$prefs"
printf '%s\n' renderD128 renderD129 | cmp - "$TEST_DIR/display-nodes"
if grep -Fqx -- --disable-gpu "$TEST_DIR/chrome-args"; then exit 1; fi

run_session
grep -Fqx '{"intl":{"selected_languages":"en-US,en"}}' "$prefs"
printf '%s\n' renderD128 renderD129 '' | cmp - "$TEST_DIR/display-nodes"
grep -Fqx -- --disable-gpu "$TEST_DIR/chrome-args"

rm "$TEST_DIR/drm/renderD128" "$TEST_DIR/drm/renderD129"
run_session
printf '\n' | cmp - "$TEST_DIR/display-nodes"
grep -Fqx -- --disable-gpu "$TEST_DIR/chrome-args"
echo 'DRM 裝置選擇、軟體回退及顯示連線中斷時的設定保存均通過。'
