#!/bin/sh
# 在暫存的 Alpine 根目錄執行校時入口，測試過程不調整主機時鐘。
set -eu
src=$(dirname "$0")/../linux/system/agenticos-time
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
mkdir -p "$work/bin" "$work/lib" "$work/dev"
: > "$work/dev/null"
cp /bin/busybox "$work/bin/busybox-real"
cp /lib/ld-musl-*.so.1 "$work/lib/"
for app in sh grep cat; do ln -s busybox-real "$work/bin/$app"; done
cp "$src" "$work/daemon"

cat > "$work/bin/busybox" <<'SH'
#!/bin/sh
set -eu
case "$*" in
    'ip -4 route show default'|'ip -6 route show default')
        if [ -f /online ] && [ "$(cat /family)" = "$2" ]; then
            printf 'default dev %s\n' "$(cat /interface)"
        fi ;;
    'ntpd -n -p time.cloudflare.com -p pool.ntp.org')
        [ -f /online ]
        [ "$$" = "$(cat /daemon-pid)" ]
        echo started >> /ntp-calls ;;
    *) exit 9 ;;
esac
SH

cat > "$work/bin/sleep" <<'SH'
#!/bin/sh
set -eu
[ "$1" = 5 ]
[ ! -e /ntp-calls ]
if [ -e /waited ]; then
    : > /online
else
    : > /waited
fi
SH
chmod 755 "$work/bin/busybox" "$work/bin/sleep"

for mode in eth0/-4 wlan0/-6; do
    printf '%s\n' "${mode%/*}" > "$work/interface"
    printf '%s\n' "${mode#*/}" > "$work/family"
    /usr/sbin/chroot "$work" /bin/sh -c 'echo "$$" > /daemon-pid; exec /bin/sh /daemon'
    [ "$(cat "$work/ntp-calls")" = started ]
    rm -- "$work/online" "$work/waited" "$work/ntp-calls"
done
echo 'IPv4 與 IPv6 首次取得路由後，皆以同一個受監督的程序啟動一次 NTP 用戶端。'
