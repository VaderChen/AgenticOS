#!/bin/sh
# 在暫存的 Alpine 根目錄執行原始 Wi-Fi 服務，所有模擬檔案僅存在該目錄。
set -eu
src=$(dirname "$0")/../linux/system/agenticos-wifi
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
mkdir -p "$work"/bin "$work"/lib "$work"/fake "$work"/run "$work"/dev "$work"/etc "$work"/proc "$work"/sys/class/net/lo "$work"/var/lib/agenticos-dev
: > "$work/dev/null"
printf '100.00 0.00\n' > "$work/proc/uptime"
cp /bin/busybox "$work/bin/"
cp /lib/ld-musl-*.so.1 "$work/lib/"
for b in sh mkdir chmod mv rm grep sed tail head awk date touch cat stat; do ln -s busybox "$work/bin/$b"; done
cp "$src" "$work/daemon"
mkdir -p "$work/run/agenticos-installer" "$work/sys/class/net/wlan-test/phy80211"
[ "$(/usr/sbin/chroot "$work" /bin/sh /daemon --interface)" = wlan-test ]
[ ! -e "$work/run/agenticos-wifi" ]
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
     status)
       if [ "$i" = 10 ]; then echo wpa_state=DISCONNECTED
       else
         printf 'bssid=00:00:00:00:00:00\nssid=%s\nid=0\nwpa_state=COMPLETED\nkey_mgmt=WPA2-PSK\n' "$ssid"
         case "$i" in 8|9) echo freq=5180;; 11) :;; 12) echo freq=5935;; 13) echo freq=2484;; *) echo freq=2412;; esac
       fi;;
     signal_poll)
       case "$i" in
         6|7) printf 'RSSI=-54\nLINKSPEED=72\nNOISE=-93\nFREQUENCY=2412\nWIDTH=20 MHz\nAVG_RSSI=-%s\n' "$((60+i))";;
         8) printf 'RSSI=-72\nLINKSPEED=433\nNOISE=-94\nFREQUENCY=5180\nWIDTH=80 MHz\nAVG_RSSI=-75\nCENTER_FRQ1=5210\n';;
         9) printf 'RSSI=-65\nLINKSPEED=999\nNOISE=-90\nFREQUENCY=2412\nWIDTH=40 MHz\nAVG_RSSI=-66\nCENTER_FRQ1=2422\n';;
         11) printf 'RSSI=-54\nLINKSPEED=1200\nNOISE=999\nFREQUENCY=5955\nWIDTH=80+80 MHz\nCENTER_FRQ1=5985\nCENTER_FRQ2=6145\n';;
         12) printf 'RSSI=-54\nAVG_RSSI=999\nCENTER_FRQ1=100000\nCENTER_FRQ2=-1\n';;
         13) echo RSSI=-54;;
         *) printf 'RSSI=-54\nLINKSPEED=72\nNOISE=-93\nFREQUENCY=2412\nWIDTH=20 MHz\n';;
       esac;;
     scan_results) printf 'a\t1\t-54\t[WPA]\tLab\n';;
    esac;;
 sleep)
    IFS= read -r status < /run/agenticos-wifi/status
    case "$i" in
      10) [ "$status" = offline ];;
      *) [ "$status" = "online $ssid" ];;
    esac
    case "$i" in
      0|11) [ -f /run/agenticos-installer/net-ready ]; rm /run/agenticos-installer/net-ready;;
      *) [ ! -e /run/agenticos-installer/net-ready ];;
    esac
    s=/run/agenticos-wifi/signal
    sig=$(cat "$s")
    case "$i" in
     8) [ "$sig" = -72 ];;
     9|10) [ ! -s "$s" ];;
     *) [ "$sig" = -54 ];;
    esac
    radio=/run/agenticos-wifi-link
    case "$i" in
      8) expected='5180 5 36 80 -72 -94 433 WPA2-PSK';;
      9) expected='5180 5 36 - 0 0 0 WPA2-PSK';;
      10) [ ! -e "$radio" ]; expected=;;
      11) expected='5955 6 1 80+80 -54 0 1200 WPA2-PSK';;
      12) expected='5935 6 2 - -54 0 0 WPA2-PSK';;
      13) expected='2484 2.4 14 - -54 0 0 WPA2-PSK';;
      *) expected='2412 2.4 1 20 -54 -93 72 WPA2-PSK';;
    esac
    if [ -n "$expected" ]; then
      [ "$(stat -c %a "$radio")" = 644 ]
      IFS=$(printf '\t') read -r ver stamp nic frequency band channel width signal noise rate auth extra < "$radio"
      [ "$ver" = v1 ] && [ "$nic" = lo ] && [ -z "$extra" ]
      [ "$frequency $band $channel $width $signal $noise $rate $auth" = "$expected" ]
      [ "$stamp" -le "$((100+2*i))" ] && [ "$stamp" -ge "$((98+2*i))" ]
    fi
    details=/run/agenticos-wifi-link-details
    case "$i" in
      6|7) extra_expected="-$((60+i)) 0 0";;
      8) extra_expected='-75 5210 0';;
      11) extra_expected='0 5985 6145';;
      *) extra_expected=;;
    esac
    if [ -n "$extra_expected" ]; then
      [ "$(stat -c %a "$details")" = 644 ]
      IFS=$(printf '\t') read -r ver detail_stamp nic avg center1 center2 extra < "$details"
      [ "$ver" = v1 ] && [ "$detail_stamp" = "$stamp" ] && [ "$nic" = lo ] && [ -z "$extra" ]
      [ "$avg $center1 $center2" = "$extra_expected" ]
    else
      [ ! -e "$details" ]
    fi
    stat -c '%i' "$s" >> /signal-inodes
    if [ "$i" = 0 ]; then /bin/busybox touch -t 200001010000 /etc/agenticos/wifi-ready; fi
    stat -c %Y /etc/agenticos/wifi-ready >> /ready-times
    if [ "$i" = 13 ]; then echo DONE > /finished; exit 25; fi
    echo $((i+1)) > /seq
    printf '%s.00 0.00\n' "$((102+2*i))" > /proc/uptime;;
 *) exit 3;;
esac
SCENARIO
chmod 755 "$work/fake/scenario"
for cmd in wpa_supplicant udhcpc ntpd ip wpa_cli sleep; do ln -s scenario "$work/fake/$cmd"; done
rc=0
env PATH=/fake:/bin /usr/sbin/chroot "$work" /bin/sh /daemon lo || rc=$?
[ "$rc" = 25 ] && [ "$(cat "$work/finished")" = DONE ] || { echo "無法完成模擬 rc=$rc" >&2; exit 1; }
n=$(grep -cx status "$work/wpa-calls")
polls=$(grep -cx signal_poll "$work/wpa-calls")
writes=$(awk 'NR>1 && $1!=p {c++} {p=$1} END{print c+0}' "$work/signal-inodes")
persist=$(head -1 "$work/ready-times")
changed=$(awk -v first="$persist" '$1!=first{n++} END{print n+0}' "$work/ready-times")
echo "14 輪查詢  status=$n  signal_poll=$polls  signal更換=$writes  首次設定標記時間遭更新的後續輪數=$changed"
[ "$n" = 14 ] && [ "$polls" = 13 ] && [ "$writes" = 3 ] && [ "$changed" = 0 ] && [ ! -e "$work/ntp-starts" ]
