#!/bin/sh
# 在暫存 Alpine 根目錄驗證保存、切換、忘記與設定回復。
set -eu
helper=${1:?請指定 agenticos-wifi-profile 的執行檔}
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
mkdir -p "$work/bin" "$work/lib" "$work/fake" "$work/run/agenticos-wifi" "$work/dev" \
    "$work/etc/agenticos" "$work/sys/class/net/lo" "$work/var/lib/agenticos-dev" "$work/opt/agenticos"
: > "$work/dev/null"
cp /bin/busybox "$work/bin/"
cp /lib/ld-musl-*.so.1 "$work/lib/"
for name in sh mkdir chmod mv rm grep sed tail head awk date touch cat cp cmp mktemp sync find; do
    ln -s busybox "$work/bin/$name"
done
cp "$helper" "$work/opt/agenticos/agenticos-wifi-profile"
cp "$source_dir/linux/system/agenticos-wifi" "$work/daemon"
cat > "$work/etc/agenticos/wifi.conf" <<'CONFIG'
ctrl_interface=/run/wpa_supplicant
# 保留這個說明與既有網路。
network={
 ssid=4c6162
 key_mgmt=NONE
}
network={
 ssid="Guest"
 psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
}
CONFIG
chmod 600 "$work/etc/agenticos/wifi.conf"
cat > "$work/fake/scenario" <<'SCENARIO'
#!/bin/sh
set -eu
state=/run/agenticos-wifi
config=/etc/agenticos/wifi.conf
profile=/opt/agenticos/agenticos-wifi-profile
case "${0##*/}" in
    wpa_supplicant|udhcpc) exec /bin/busybox sleep 60;;
    ip) case "$*" in
        '-4 addr show lo') echo '    inet 192.0.2.2/24';;
        'route show default') echo 'default via 192.0.2.1 dev lo';;
        esac;;
    wpa_cli)
        case "$5" in
            reconfigure)
                if grep -q 'ssid=42726f6b656e' "$config"; then echo FAIL; else echo OK; fi;;
            list_networks)
                printf 'network id / ssid / bssid / flags\n'
                "$profile" --list-from "$config" | awk -F '\t' '{printf "%s\t%s\tany\t\n",NR-1,$2}';;
            select_network) printf '%s\n' "$6" > /selected; echo OK;;
            status)
                id=0
                if [ -f /selected ]; then read -r id < /selected; fi
                name=$("$profile" --list-from "$config" | awk -F '\t' -v id="$id" 'NR == id+1 { print $2; exit }')
                printf 'id=%s\nssid=%s\nwpa_state=COMPLETED\n' "$id" "$name";;
            scan_results|scan|signal_poll|reassociate|enable_network) :;;
        esac;;
    sleep)
        i=0
        if [ -f /step ]; then read -r i < /step; fi
        case "$i" in
            0)
                [ "$(cat /selected)" = 1 ]
                [ "$(awk 'END{print NR}' "$state/saved")" = 2 ]
                printf 'New Lab\n\n' > "$state/request";;
            1)
                [ "$(cat /selected)" = 2 ]
                [ "$(awk 'END{print NR}' "$state/saved")" = 3 ]
                grep -q '0123456789abcdef0123456789abcdef' "$config"
                printf 'forget 4c6162 fixture\n' > "$state/manage";;
            2)
                [ "$(cat "$state/reply-fixture")" = ok ]
                [ "$(awk 'END{print NR}' "$state/saved")" = 2 ]
                if grep -q '^4c6162[[:space:]]' "$state/saved"; then exit 1; fi
                cp "$config" /expected
                printf 'Broken\n\n' > "$state/request";;
            3)
                cmp "$config" /expected
                grep -q 'ssid=4e6577204c6162' "$config"
                grep -q 'ssid="Guest"' "$config"
                "$profile" --saved --json > /saved-json
                echo DONE > /finished
                exit 25;;
        esac
        echo $((i+1)) > /step;;
esac
SCENARIO
chmod 755 "$work/fake/scenario"
for name in wpa_supplicant udhcpc ip wpa_cli sleep; do ln -s scenario "$work/fake/$name"; done
/usr/sbin/chroot "$work" /opt/agenticos/agenticos-wifi-profile --connect-saved Guest > "$work/cli" &
client=$!
for n in 1 2 3 4 5 6 7 8 9 10; do
    [ ! -f "$work/run/agenticos-wifi/manage" ] || break
    sleep 0.1
done
[ -f "$work/run/agenticos-wifi/manage" ]
rc=0
env PATH=/fake:/bin /usr/sbin/chroot "$work" /bin/sh /daemon lo || rc=$?
wait "$client"
[ "$rc" = 25 ] && [ "$(cat "$work/finished")" = DONE ]
grep -q 'Wi-Fi 設定已套用' "$work/cli"
grep -q '"name":"Guest"' "$work/saved-json"
grep -q '"name":"New Lab"' "$work/saved-json"
if grep -q '0123456789abcdef' "$work/saved-json"; then exit 1; fi
printf '%s\n' 'Wi-Fi 多組保存、CLI 切換、忘記、私有設定與 RECONFIGURE 失敗回復通過。'
