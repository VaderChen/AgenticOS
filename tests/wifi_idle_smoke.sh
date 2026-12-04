#!/bin/sh
# 在暫存的 Alpine 根目錄執行原始 Wi-Fi 服務，所有模擬檔案僅存在該目錄。
set -eu
src=$(dirname "$0")/../linux/agenticos-wifi
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
mkdir -p "$work"/bin "$work"/lib "$work"/fake "$work"/run "$work"/dev "$work"/etc "$work"/sys/class/net/lo "$work"/var/lib/agenticos-dev
: > "$work/dev/null"
cp /bin/busybox "$work/bin/"
cp /lib/ld-musl-*.so.1 "$work/lib/"
for b in sh mkdir chmod mv rm grep sed tail head awk date touch cat stat; do ln -s busybox "$work/bin/$b"; done
cp "$src" "$work/daemon"
cat > "$work/fake/scenario" <<'SCENARIO'
#!/bin/sh
set -eu
i=0
[ ! -f /seq ] || read -r i < /seq
ssid='Lab = A\B '
case "$i" in 11|12|13) ssid='網路 二';; esac
case "${0##*/}" in
 wpa_supplicant|udhcpc) exec /bin/busybox sleep 60;;
 ntpd) echo started >> /ntp-starts;;
 ip) case "$*" in '-4 addr show lo') echo '    inet 192.0.2.2/24';; 'route show default') echo 'default via 192.0.2.1 dev lo';; esac;;
 wpa_cli)
    echo "$5" >> /wpa-calls
    case "$5" in
     status) if [ "$i" = 10 ]; then echo wpa_state=DISCONNECTED; else printf 'bssid=00:00:00:00:00:00\nssid=%s\nid=0\nwpa_state=COMPLETED\n' "$ssid"; fi;;
     signal_poll) case "$i" in 8) echo RSSI=-72;; 9) echo FAIL;; *) echo RSSI=-54;; esac;;
     scan_results) printf 'a\t1\t-54\t[WPA]\tLab\n';;
    esac;;
 sleep)
    IFS= read -r status < /run/agenticos-wifi/status
    case "$i" in
      10) [ "$status" = offline ];;
      *) [ "$status" = "online $ssid" ];;
    esac
    s=/run/agenticos-wifi/signal
    sig=$(cat "$s")
    case "$i" in
     8) [ "$sig" = -72 ];;
     9|10) [ ! -s "$s" ];;
     *) [ "$sig" = -54 ];;
    esac
    stat -c '%i' "$s" >> /signal-inodes
    if [ "$i" = 0 ]; then /bin/busybox touch -t 200001010000 /etc/agenticos/wifi-ready; fi
    stat -c %Y /etc/agenticos/wifi-ready >> /ready-times
    if [ "$i" = 13 ]; then echo DONE > /finished; exit 25; fi
    echo $((i+1)) > /seq;;
 *) exit 3;;
esac
SCENARIO
chmod 755 "$work/fake/scenario"
for cmd in wpa_supplicant udhcpc ntpd ip wpa_cli sleep; do ln -s scenario "$work/fake/$cmd"; done
rc=0
env PATH=/fake:/bin /usr/sbin/chroot "$work" /bin/sh /daemon lo || rc=$?
[ "$rc" = 25 ] && [ "$(cat "$work/finished")" = DONE ] || { echo "無法完成模擬 rc=$rc" >&2; exit 1; }
n=$(grep -cx status "$work/wpa-calls")
writes=$(awk 'NR>1 && $1!=p {c++} {p=$1} END{print c+0}' "$work/signal-inodes")
persist=$(head -1 "$work/ready-times")
changed=$(awk -v first="$persist" '$1!=first{n++} END{print n+0}' "$work/ready-times")
echo "14 輪查詢  status=$n  signal更換=$writes  首次設定標記時間遭更新的後續輪數=$changed"
[ "$n" = 14 ] && [ "$writes" = 3 ] && [ "$changed" = 0 ] && [ ! -e "$work/ntp-starts" ]
