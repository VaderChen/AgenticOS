#!/bin/sh
# 以管理員在已驗證的建置目錄執行。預設不廣播、不接收。
set -eu
cd "$(dirname "$0")"
test "$(id -u)" = 0
apk add dbus dbus-openrc bluez bluez-openrc polkit setpriv
test -x /bin/setpriv
# 獨占模式會暫停網路。只有管理員明確選用時才安裝，既有自訂設定不自動取代。
if [ "${AGENTICOS_AIRDROP_PROFILE:-}" = mt7925-exclusive ]; then
    test -r mt7925-exclusive.toml
    profile=$(mktemp)
    trap 'rm -f "$profile"' EXIT
    for dev in /sys/class/net/*/device; do
        [ -r "$dev/vendor" ] && [ -r "$dev/device" ] || continue
        [ "$(cat "$dev/vendor")" = 0x14c3 ] || continue
        case "$(cat "$dev/device")" in
            0x7925|0x0717)
                id=$(cat "$dev/device")
                key="14c3:${id#0x}"
                if ! grep -Fq "$key" "$profile"; then
                    sed "s/14c3:7925/$key/g" mt7925-exclusive.toml >>"$profile"
                fi ;;
        esac
    done
    [ -s "$profile" ] || { echo '未找到支援的 MT7925 網卡。' >&2; exit 1; }
    mkdir -p /etc/owly
    if [ -e /etc/owly/drivers.toml ] && ! cmp -s "$profile" /etc/owly/drivers.toml; then
        echo '已有自訂 drivers.toml，請先核對設定。' >&2
        exit 1
    fi
    apk add hostapd iw
    install -m 644 "$profile" /etc/owly/drivers.toml
    if [ ! -e /etc/owly/radio.toml ]; then
        printf 'allow_untested = true\n' >/etc/owly/radio.toml
    fi
    touch /etc/owly/allow-offline
fi
mkdir -p /opt/agenticos /usr/share/dbus-1/system.d /usr/share/polkit-1/actions /usr/share/licenses/owly
install -m 755 owly /opt/agenticos/owly
install -m 755 owlyd /opt/agenticos/owlyd
install -m 644 owly.LICENSE /usr/share/licenses/owly/LICENSE
install -m 644 io.github.t4t5.Owly.conf /usr/share/dbus-1/system.d/
install -m 644 io.github.t4t5.Owly.policy /usr/share/polkit-1/actions/
install -m 755 owlyd.init /etc/init.d/owlyd
if [ "${AGENTICOS_AIRDROP_DESKTOP:-0}" = 1 ]; then
    id agenticos >/dev/null
    mkdir -p /etc/polkit-1/rules.d
    install -m 644 agenticos.rules /etc/polkit-1/rules.d/49-agenticos-airdrop.rules
fi
rc-service dbus status || rc-service dbus start
rc-service bluetooth status || rc-service bluetooth start
rc-service polkit status || rc-service polkit start
rc-service owlyd restart
rc-update add owlyd default
