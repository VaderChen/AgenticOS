#!/bin/sh
# 只在隔離容器內建立測試用帳號、OTA 目錄和固定更新回覆。
set -eu
cd "$(dirname "$0")/.."
. scripts/build-env.sh
work=$(mktemp -d)
trap 'rm -f "$work/agenticos-ota"; rmdir "$work"' EXIT
case "$(uname -m)" in arm64|aarch64) cpu=aarch64;; x86_64) cpu=x86_64;; *) exit 2;; esac
zig cc -target "$cpu-linux-musl" -static -Os -Wall -Wextra -Werror linux/tablet/tablet-ota.c -o "$work/agenticos-ota"
docker run --network none --rm -i -v "$work/agenticos-ota:/usr/local/bin/agenticos-ota:ro" \
    alpine:3.24.4 /bin/sh -eu <<'TEST'
mkdir -m700 /etc/agenticos
mkdir -p /usr/local/sbin
adduser -D -u 1002 operator1
adduser -D -u 1003 -G operator1 operator2
echo 'operator1 1002' >/etc/agenticos/ota-user
echo '0.26.1211 build 0814' >/etc/agenticos/version
if agenticos-ota --serve; then exit 1; fi
chmod 600 /etc/agenticos/ota-user
cat >/usr/local/sbin/agenticos-package-update <<'MOCK'
#!/bin/sh
set -eu
token=$(printf '%064d' 3)
echo "$1" >>/run/calls
case "$1" in
    check)
        printf 'available\n0\n新版本\n%s\n123\n測試套件\n\n' "$token" >/run/agenticos-ota/status ;;
    apply)
        [ "$2" = "$token" ] && [ "$#" = 2 ]
        sleep 1
        echo done >/run/agenticos-ota/status
        echo 新版本 >/etc/agenticos/version ;;
    *) exit 2 ;;
esac
MOCK
chmod 755 /usr/local/sbin/agenticos-package-update
agenticos-ota --serve &
server=$!
trap 'kill "$server" || :' EXIT
for n in $(seq 1 50);do [ -S /run/agenticos-ota/control.sock ] && break; sleep .05;done
call() { su -s /bin/sh operator1 -c "agenticos-ota $*"; }
wait_idle() {
    for n in $(seq 1 60);do
        if call status |grep -qx 'running=0'; then return 0;fi
        sleep .05
    done
    return 1
}
if su -s /bin/sh operator2 -c 'agenticos-ota status' 2>/dev/null;then exit 1;fi
if call 'apply invalid' 2>/dev/null;then exit 1;fi
if call 'check extra' 2>/dev/null;then exit 1;fi
call status |grep -qx 'installed=0.26.1211 build 0814'
call check |grep -qx 'running=1'
wait_idle
if call "apply $(printf '%064d' 4)";then exit 1;fi
call "apply $(printf '%064d' 3)"|grep -qx 'running=1'
if call check;then exit 1;fi
wait_idle
call status |grep -qx 'installed=新版本'
[ "$(cat /run/calls)" = "$(printf 'check\napply')" ]
echo 'operator1 1003' >/etc/agenticos/ota-user
if call status 2>/dev/null;then exit 1;fi
echo '平板 OTA 通過帳號與 UID、同群組拒絕、參數、計畫識別碼、重複安裝及更新後版號測試。'
TEST
