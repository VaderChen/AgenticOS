#!/bin/sh
# 選用 YourDesk 應用程式的本機安裝入口。
set -eu
cd "$(dirname "$0")"
case "$(uname -m)/$(cat architecture)" in
    aarch64/arm64|x86_64/amd64) ;;
    *) echo 'YourDesk 套件與此裝置架構不符。' >&2; exit 2 ;;
esac
test -x agenticos-yourdesk
test -s licenses/yourdesk/LICENSE.md

# YourDesk 直連的首次 TLS 初始化也可使用 Linux 的機器識別碼。
if [ ! -s /etc/machine-id ]; then
    machine_id=$(cat /var/lib/dbus/machine-id 2>/dev/null || true)
    if [ "${#machine_id}" -ne 32 ] || [ "$machine_id" = 00000000000000000000000000000000 ] ||
            ! printf '%s\n' "$machine_id" | grep -Eq '^[0-9a-f]{32}$'; then
        machine_id=$(tr -d '-' </proc/sys/kernel/random/uuid)
    fi
    staged_id=$(mktemp /etc/.machine-id.XXXXXX)
    trap 'rm -f "$staged_id"' EXIT
    printf '%s\n' "$machine_id" >"$staged_id"
    chmod 0444 "$staged_id"
    if [ ! -s /etc/machine-id ]; then
        mv -f "$staged_id" /etc/machine-id
    else
        rm -f "$staged_id"
    fi
    trap - EXIT
fi

dest=/opt/agenticos/yourdesk
mkdir -p "$dest/licenses"
cp -R licenses/. "$dest/licenses/"
install -m 644 yourdesk-source-revision "$dest/"
next=$(mktemp "$dest/agenticos-yourdesk.XXXXXX")
trap 'rm -f "$next"' EXIT
install -m 755 agenticos-yourdesk "$next"
mv -f "$next" "$dest/agenticos-yourdesk"
