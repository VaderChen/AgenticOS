#!/bin/sh
# 以既有的救援設定與選單產生差異檔，保留先前加入的桌面更新入口。
set -eu
[ "$#" -ge 3 ] && [ "$#" -le 4 ] || { echo '用法：package-usb-admin-update.sh 原救援.apkovl.tar.gz 離線安裝器目錄 現用選單.cfg [原桌面更新.apkovl.tar.gz]' >&2; exit 2; }
base=$(realpath "$1"); live=$(realpath "$2"); menu=$(realpath "$3")
desktop=
if [ "$#" = 4 ]; then desktop=$(realpath "$4"); fi
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
stage=$(mktemp -d "$TMPDIR/admin-usb.XXXXXX")
trap 'chmod -R u+w "$stage"; rm -rf "$stage"' EXIT
mkdir -p "$stage/input" "$stage/files/boot/grub"
bsdtar -xf "$base" -C "$stage/input"
./scripts/package-admin-tools.sh X64
docker run --rm --network none -v "$PWD:/opt/src:ro" -v "$stage/input:/input:ro" \
    -v "$live:/live:ro" -v "$stage:/output" alpine:3.24.4 sh /opt/src/linux/installer/usb/build-overlay
(cd "$stage" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --format newc -cf overlay.cpio agenticos-usb.apkovl.tar.gz)
gzip -1c "$stage/overlay.cpio" > "$stage/files/boot/agenticos-usb.cpio.gz"
cp "$menu" "$stage/files/boot/grub/agenticos-usb.cfg"
if ! grep -Fq -- '--id admin-tools {' "$menu"; then
    cat linux/installer/usb/admin.cfg >> "$stage/files/boot/grub/agenticos-usb.cfg"
fi
if [ -n "$desktop" ]; then
    grep -Fq -- '--id desktop-update {' "$menu"
    docker run --rm --network none -v "$desktop:/desktop-old.tgz:ro" -v "$PWD/dist/linux-X64/agenticos-desktop:/latest:ro" \
        -v "$PWD/linux/installer/usb/refresh-desktop:/refresh:ro" -v "$stage:/output" alpine:3.24.4 sh /refresh
    (cd "$stage" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --format newc -cf desktop.cpio agenticos-desktop-update.apkovl.tar.gz)
    gzip -1c "$stage/desktop.cpio" > "$stage/files/boot/agenticos-desktop-update.cpio.gz"
fi
COPYFILE_DISABLE=1 bsdtar -czf "$stage/usb.tgz" -C "$stage/files" boot
mv "$stage/usb.tgz" dist/AgenticOS-AdminTools-USB-X64.tar.gz
