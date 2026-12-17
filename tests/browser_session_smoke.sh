#!/bin/sh
# 模擬 DRM 裝置選擇及顯示連線中斷，檢查軟體回退和設定檔寫入。
set -eu
session=${1:-linux/browser/session}
TEST_DIR=$(mktemp -d)
trap 'rm -rf "$TEST_DIR"' EXIT
REAL_SOCAT=$(command -v socat)
export TEST_DIR REAL_SOCAT HOME="$TEST_DIR/home" PATH="$TEST_DIR/bin:$PATH"
mkdir -p "$TEST_DIR/bin" "$TEST_DIR/drm" "$HOME"
sed -e "s|/run/agenticos-cache|$TEST_DIR/cache|g" -e '/^export PATH=/d' -e "s|/run/agenticos-browser/open|$TEST_DIR/open|g" -e "s|/dev/dri/|$TEST_DIR/drm/|g" "$session" > "$TEST_DIR/session"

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
test "$1" = -b && test "$2" = 131072 && test "$3" = STDIO || exit 1
case "$4" in UNIX-CONNECT:*/rfb) touch "$TEST_DIR/relay-ready" ;; *) exit 1 ;; esac
# 等待視窗及瀏覽器就緒，再讓工作階段觀察到通道已退出。
while [ ! -e "$TEST_DIR/browser-ready" ] || [ ! -e "$TEST_DIR/wm-pid" ]; do sleep 0.1; done
RELAY

cat > "$TEST_DIR/bin/agenticos-x11-dri3" <<'DRI3'
#!/bin/sh
test "${1##*/}" = "${TEST_DRI3_NODE:-}"
DRI3

chmod 755 "$TEST_DIR/bin/"*
run_session() {
    rm -f "$TEST_DIR/relay-ready" "$TEST_DIR/saved" "$TEST_DIR/browser-ready" "$TEST_DIR/wm-pid" "$TEST_DIR/display-nodes"
    timeout 8 bash "$TEST_DIR/session"
    test -e "$TEST_DIR/saved"
    test -e "$TEST_DIR/relay-ready"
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

if grep -q -- --disk-cache-dir "$TEST_DIR/chrome-args"; then exit 1; fi
mkdir "$TEST_DIR/cache"
run_session
grep -Fxq -- "--disk-cache-dir=$TEST_DIR/cache/http" "$TEST_DIR/chrome-args"
grep -Fxq -- --disk-cache-size=33554432 "$TEST_DIR/chrome-args"
grep -Fqx '{"intl":{"selected_languages":"en-US,en"}}' "$prefs"
printf '%s\n' renderD128 renderD129 '' | cmp - "$TEST_DIR/display-nodes"
grep -Fqx -- --disable-gpu "$TEST_DIR/chrome-args"

rm "$TEST_DIR/drm/renderD128" "$TEST_DIR/drm/renderD129"
run_session
printf '\n' | cmp - "$TEST_DIR/display-nodes"
grep -Fqx -- --disable-gpu "$TEST_DIR/chrome-args"
echo 'DRM 裝置選擇、軟體回退及顯示連線中斷時的設定保存均通過。'

printf '%s\n' 'https://example.test/login?token=sample' > "$TEST_DIR/start"
AGENTICOS_CHROME_OPEN_FD=5 run_session 5<"$TEST_DIR/start"
grep -Fxq -- --no-startup-window "$TEST_DIR/chrome-args"
if grep -Fq 'https://' "$TEST_DIR/chrome-args"; then exit 1; fi
AGENTICOS_CHROME_OPEN_FD=5 run_session 5</dev/null
grep -Fxq 'https://www.google.com/' "$TEST_DIR/chrome-args"

# 沒有寫入端時仍應開首頁，排隊中的連結則不額外載入首頁。
mkfifo "$TEST_DIR/open"
AGENTICOS_CHROME_OPEN_PIPE=1 run_session
grep -Fxq 'https://www.google.com/' "$TEST_DIR/chrome-args"
chmod 400 "$TEST_DIR/open"
AGENTICOS_CHROME_OPEN_PIPE=1 run_session
grep -Fxq 'https://www.google.com/' "$TEST_DIR/chrome-args"
chmod 600 "$TEST_DIR/open"
exec 9<>"$TEST_DIR/open"
printf '%s\n' 'https://example.test/queued' >&9
AGENTICOS_CHROME_OPEN_PIPE=1 run_session 9>&-
exec 9>&-
grep -Fxq -- --no-startup-window "$TEST_DIR/chrome-args"
echo '網址管線未接上與已有連結排隊的啟動測試通過。'

# 用實際的命令讀取函式驗證多分頁、無效網址及分段傳送。
sed -n '/^valid_url() {/,/^}/p; /^read_urls() {/,/^}/p' "$session" > "$TEST_DIR/urls"
cat > "$TEST_DIR/bin/google-chrome-stable" <<'CHROME'
#!/bin/sh
set -eu
test "$2" = --new-tab && test "$3" = --
shift 3
echo "$#" >> "$TEST_DIR/counts"
printf '%s\n' "$@" >> "$TEST_DIR/received"
CHROME
cat >>"$TEST_DIR/urls" <<'CHECK'
set -eu
profile=$TEST_DIR
chrome=$$
"$REAL_SOCAT" -u UNIX-LISTEN:"$profile/SingletonSocket" OPEN:/dev/null &
sock=$!
trap 'kill "$sock" 2>/dev/null || :; wait "$sock" 2>/dev/null || :' EXIT
until [ -S "$profile/SingletonSocket" ]; do sleep 0.01; done
for ((i=1;i<=33;i++)); do echo "https://test.invalid/$i"; done >"$TEST_DIR/expected"
read_urls <"$TEST_DIR/expected"
printf '16\n16\n1\n' | cmp - "$TEST_DIR/counts"
{
    printf '%s\n' 'file:///tmp/ignore' 'https://bad url' 'https://test.invalid/34'
    printf 'https://test.inv'
    sleep 0.2
    printf 'alid/35?a=1&b=2\n'
} | read_urls
printf '%s\n' 'https://test.invalid/34' 'https://test.invalid/35?a=1&b=2' >>"$TEST_DIR/expected"
cmp "$TEST_DIR/expected" "$TEST_DIR/received"
printf '%s\n' 'https://test.invalid/37' | read_urls 'https://test.invalid/36'
printf 'alid/38\n' | read_urls '' 'https://test.inv'
printf '%s\n' 'https://test.invalid/36' 'https://test.invalid/37' 'https://test.invalid/38' >> "$TEST_DIR/expected"
cmp "$TEST_DIR/expected" "$TEST_DIR/received"
echo '35 個分頁依序送出，已排隊的 33 個網址合併為三次呼叫，無效網址略過，半行可接續。'
CHECK
timeout 8 bash "$TEST_DIR/urls"
