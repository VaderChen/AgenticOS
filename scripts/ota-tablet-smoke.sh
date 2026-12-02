#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
if [ "$#" != 2 ]; then echo '用法：ota-tablet-smoke.sh <Mac 區網 IPv4> <TB-X705F 的 Wi-Fi IPv4>' >&2; exit 2; fi
mac_ip=$1
tablet_ip=$2
case "$mac_ip:$tablet_ip" in *[!0-9.:]*) exit 2;; esac
adb_bin=${ADB:-adb}
ssl=${OPENSSL:-openssl}
artifacts=${CARGO_TARGET_DIR:-target}
[ -x dist/recovery-update-ARM64 ] || { echo '請先建置 recovery 更新器' >&2; exit 1; }
[ "$("$adb_bin" -d shell getprop ro.product.device | tr -d '\r\n')" = X705F ] || { echo 'USB 未連到 X705F' >&2; exit 1; }
"$adb_bin" -d shell ip -4 addr show wlan0 | awk -v want="$tablet_ip" '$1=="inet" {split($2,a,"/"); if(a[1]==want) good=1} END {exit !good}'
umask 077
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-ota.XXXXXX")
remote=
server=
cleanup() {
    if [ -n "$server" ]; then kill "$server" 2>/dev/null || true; wait "$server" 2>/dev/null || true; fi
    case "$remote" in /data/local/tmp/agenticos-ota.????????)
        if ! "$adb_bin" -d shell "rm -rf '$remote' && test ! -e '$remote'"; then echo "實機測試目錄待清理：$remote" >&2; return 1; fi;;
    esac
    rm -rf "$work"
}
trap 'code=$?; trap - EXIT; cleanup || exit 1; exit "$code"' EXIT
cargo build --locked --release -p agenticos-update --examples --bin agenticos-update
host="$artifacts/release/agenticos-update"
"$artifacts/release/examples/smoke-images" "$work"
"$host" keygen "$work/keys"
board=TB-X705F-SMOKE
"$host" pack "$work/keys/release.pk8" "$board" 1 "$work/one.img" "$work/one.aos"
"$host" pack "$work/keys/release.pk8" "$board" 2 "$work/two.img" "$work/two.aos"
cat > "$work/ca.conf" <<'CERT'
[req]
distinguished_name=dn
prompt=no
x509_extensions=ca
[dn]
CN=AgenticOS OTA smoke CA
[ca]
basicConstraints=critical,CA:TRUE
keyUsage=critical,keyCertSign
CERT
cat > "$work/server.ext" <<CERT
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=IP:$mac_ip
CERT
"$ssl" req -new -x509 -nodes -newkey rsa:2048 -days 2 -sha256 -config "$work/ca.conf" -keyout "$work/ca.key" -out "$work/ca.pem" 2>/dev/null
"$ssl" req -new -nodes -newkey rsa:2048 -subj /CN=ota-smoke -keyout "$work/server.key" -out "$work/server.csr" 2>/dev/null
"$ssl" x509 -req -in "$work/server.csr" -CA "$work/ca.pem" -CAkey "$work/ca.key" -set_serial 2 -days 2 -sha256 -extfile "$work/server.ext" -out "$work/server.pem" 2>/dev/null
"$ssl" x509 -in "$work/server.pem" -outform DER -out "$work/server.der"
"$ssl" pkcs8 -topk8 -nocrypt -in "$work/server.key" -outform DER -out "$work/server.pk8"
remote=$("$adb_bin" -d shell 'mktemp -d /data/local/tmp/agenticos-ota.XXXXXXXX' | tr -d '\r\n')
case "$remote" in /data/local/tmp/agenticos-ota.????????) ;; *) echo '無效的測試目錄' >&2; exit 1;; esac
"$adb_bin" -d push dist/recovery-update-ARM64 "$remote/update" >/dev/null
"$adb_bin" -d shell chmod 700 "$remote/update"
"$adb_bin" -d push "$work/base.img" "$work/keys/release.pub" "$remote/" >/dev/null
"$adb_bin" -d shell "$remote/update" sandbox-init "$remote/device" "$board" "$remote/release.pub" "$remote/base.img"
on_tablet() { "$adb_bin" -d shell -T "$remote/update" --sandbox "$remote/device" "$@"; }
on_tablet apply - < "$work/one.aos"
on_tablet confirm 1
"$adb_bin" -d push "$work/ca.pem" "$remote/device/ca.pem" >/dev/null
"$artifacts/release/examples/https-fixture" "$mac_ip" "$tablet_ip" "$work/server.der" "$work/server.pk8" "$work/two.aos" "$work/port" &
server=$!
i=0
while [ ! -s "$work/port" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i+1)); done
on_tablet pull "https://$mac_ip:$(cat "$work/port")/candidate.aos"
wait "$server"; server=
on_tablet rollback
"$adb_bin" -d pull "$remote/device/boot.test" "$work/actual.img" >/dev/null
cp "$work/one.img" "$work/expected.img"
dd if=/dev/zero of="$work/expected.img" bs=1 count=1 seek=1048575 conv=notrunc 2>/dev/null
cmp "$work/expected.img" "$work/actual.img"
echo 'TB-X705F 實機通過 USB 更新、Wi-Fi HTTPS 更新及回復後的逐位元組核對（普通檔案）。'
