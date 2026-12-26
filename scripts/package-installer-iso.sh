#!/bin/sh
# 整合已驗證的 Alpine 開機媒體、圖形精靈與套件簽章公鑰。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) cpu=aarch64;; X64) cpu=x86_64;; *) exit 2;; esac
if [ "$#" -gt 2 ] || [ "${2:-standard}" != standard ]; then echo '每種架構只提供標準 ISO，開發工具由安裝精靈選取。' >&2; exit 2; fi
base="$PWD/build/host/installer/alpine-standard-3.24.4-$cpu.iso"
case "$cpu" in
aarch64) digest=c0e2e9a8cb2f4848c5dc56ba26f58fbe4fdabdd35780b25a6c36f217ef67359f;;
x86_64) digest=92e3e4e4c6b8e265a889278de2a633c0f1456ca52820952666ecb395c3d23582;;
esac
stage=$(mktemp -d "$TMPDIR/installer.XXXXXX")
out="$PWD/dist/AgenticOS-$1-standard.iso"
trap 'rm -rf "$stage"' EXIT
if [ ! -s "$base" ]; then
    curl -fL "https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/$cpu/${base##*/}" -o "$stage/base"
    echo "$digest  $stage/base" | shasum -a 256 -c -
    mv "$stage/base" "$base"
fi
echo "$digest  $base" | shasum -a 256 -c -
live="$stage/root"; mkdir -p "$live/etc/apk/keys" "$live/etc/init.d" "$live/etc/runlevels/default" "$live/opt/agenticos/apps" "$live/usr/local/libexec" "$live/usr/local/sbin"
./scripts/package-admin-tools.sh "$1"
linux/installer/admin/stage "$live" "$PWD/dist/AgenticOS-AdminTools-$1.tar.gz" "$PWD/dist/linux-$1/fonts"
touch "$live/etc/.default_boot_services"
printf 'alpine-base\nalpine-conf\nwpa_supplicant\n' > "$live/etc/apk/world"
install -m644 build/host/installer/trust/package.rsa.pub "$live/etc/apk/keys/"
mkdir -p "$live/etc/agenticos"
install -m644 VERSION "$live/etc/agenticos/version"
install -m644 linux/installer/release-url "$live/etc/agenticos/"
install -m755 linux/installer/live "$live/usr/local/libexec/agenticos-installer"
install -m755 linux/installer/source "$live/usr/local/sbin/agenticos-source"
install -m755 linux/installer/live.openrc "$live/etc/init.d/agenticos-installer"
install -m755 linux/installer/agenticos.openrc "$live/etc/init.d/agenticos"
install -m755 linux/installer/agenticos-wifi.openrc "$live/etc/init.d/agenticos-wifi"
for svc in agenticos agenticos-installer agenticos-wifi; do ln -s "/etc/init.d/$svc" "$live/etc/runlevels/default/$svc"; done
install -m755 "dist/linux-$1/agenticos" "$live/opt/agenticos/"
install -m755 "dist/linux-$1/agenticos-wifi-profile" linux/system/agenticos-wifi linux/system/agenticos-dhcp "$live/opt/agenticos/"
install -m755 "${AGENTICOS_INSTALLER_GUI:-dist/linux-$1/agenticos-desktop}" "$live/opt/agenticos/agenticos-desktop"
# 確認桌面識別安裝狀態目錄，避免沿用缺少精靈的舊二進位檔。
LC_ALL=C grep -aqF '/run/agenticos-installer/account' "$live/opt/agenticos/agenticos-desktop"
if ! docker image inspect agenticos-local-iso-tools >/dev/null 2>&1; then
    docker build -t agenticos-local-iso-tools -f linux/installer/Containerfile linux/installer
fi
offline=${AGENTICOS_INSTALLER_OFFLINE_REPO:-"$stage/offline"}
if [ -z "${AGENTICOS_INSTALLER_OFFLINE_REPO:-}" ]; then
    sh ./scripts/package-installer-offline.sh "$1" "$offline"
fi
test -s "$offline/repository/$cpu/Packages.adb"
docker run --rm -v "$base:/base.iso:ro" -v "$stage:/work" -v "$offline:/offline:ro" agenticos-local-iso-tools sh -ec '
    cp -a /work/root /tmp/live; chown -Rh 0:0 /tmp/live; tar -czf /work/agenticos.apkovl.tar.gz -C /tmp/live .
    xorriso -indev /base.iso -outdev /work/installer.iso \
        -map /work/agenticos.apkovl.tar.gz /agenticos.apkovl.tar.gz \
        -map /offline /agenticos-offline -boot_image any replay -commit'
mv -f "$stage/installer.iso" "$out"
ls -lh "$out"
