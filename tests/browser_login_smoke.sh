#!/bin/sh
# 在新建的網路命名空間測試登入回呼。主機端使用測試埠，完全不接觸登入服務。
set -eu
if [ "${1:-}" = --inside ]; then
    cd "$2"
    touch netns
    for i in $(seq 1 120); do [ ! -s network ] || break; sleep .05; done
    test -s network
    . ./callback
    login_callback=''
    mode=web
    start_login_callback
    test -z "$login_callback"
    mode=chrome
    for app in netflix spotify; do
        AGENTICOS_STREAMING_APP="$app" start_login_callback
        test -z "$login_callback"
    done
    unset AGENTICOS_STREAMING_APP
    start_login_callback
    test -n "$login_callback"
    trap 'kill "$login_callback" 2>/dev/null || :' EXIT
    sleep .2
    awk '$2 ~ /:05AF$/ && $4=="0A" { if ($2!="0100007F:05AF") exit 1; n++ } END { if(n!=1) exit 1 }' /proc/net/tcp
    for path in '/auth/callback?code=test%2Bonly&state=test' '/success'; do
        printf 'GET %s HTTP/1.1\r\nHost: 127.0.0.1:1455\r\n\r\n' "$path" > request
        socat -T3 STDIO TCP4:127.0.0.1:1455,connect-timeout=2 <request >response
        cmp request response
    done
    kill "$login_callback"
    wait "$login_callback" || :
    trap - EXIT
    if grep -q '0100007F:05AF .* 0A ' /proc/net/tcp; then exit 1; fi
    echo 'Chrome 回呼、連續請求、隔離範圍與結束回收通過'
    exit 0
fi
test "$(id -u)" -ne 0
sandbox=${1:-"$(dirname "$0")/../linux/browser/sandbox"}
d=$(mktemp -d)
server='' child='' network=''
cleanup() {
    for pid in "$child" "$network" "$server"; do
        if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || :; wait "$pid" 2>/dev/null || :; fi
    done
    rm -f "$d/callback" "$d/netns" "$d/network" "$d/request" "$d/response"
    rmdir "$d"
}
trap cleanup EXIT
sed -n '/^start_login_callback() {/,/^}/p' "$sandbox" | sed 's/TCP4:10.0.2.2:1455,/TCP4:10.0.2.2:18479,/' > "$d/callback"
grep -q 'TCP4:10.0.2.2:18479,' "$d/callback"
socat TCP4-LISTEN:18479,bind=127.0.0.1,reuseaddr,fork,max-children=3 EXEC:/bin/cat &
server=$!
setpriv --no-new-privs unshare --map-root-user --mount-proc --pid --fork --kill-child --net sh "$0" --inside "$d" &
child=$!
for i in $(seq 1 60); do [ ! -f "$d/netns" ] || break; sleep .05; done
test -f "$d/netns"
kill -0 "$server"
if command -v slirp4netns >/dev/null; then
    set -- slirp4netns
else
    host=/var/lib/agenticos-dev/webview-vm/host
    set -- "$host/lib/ld-musl-$(uname -m).so.1" --library-path "$host/usr/lib:$host/lib" "$host/usr/bin/slirp4netns"
fi
"$@" --configure --mtu=1500 --enable-sandbox --enable-seccomp --ready-fd=3 "$child" tap0 3>"$d/network" >/dev/null &
network=$!
wait "$child"
child=''
