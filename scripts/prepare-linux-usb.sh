#!/bin/sh
# 在空目錄組合 x64 UEFI 救援與離線安裝檔，輸出可直接複製到 FAT32。
set -eu
[ "$#" = 3 ] || { echo '用法：prepare-linux-usb.sh 標準安裝.iso 完整離線套件.iso 空目錄' >&2; exit 2; }
base=$(realpath "$1"); packages=$(realpath "$2")
mkdir -p "$3"; out=$(cd "$3" && pwd)
[ -z "$(ls -A "$out")" ] || { echo '輸出目錄已有檔案。' >&2; exit 1; }
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
work=$(mktemp -d "$TMPDIR/usb-media.XXXXXX")
trap 'chmod -R u+w "$work"; rm -r "$work"' EXIT
mkdir -p "$work/input" "$out/boot/grub" "$out/efi/boot"
bsdtar -xf "$base" -C "$out" apks boot/vmlinuz-lts boot/initramfs-lts boot/modloop-lts .alpine-release
bsdtar -xOf "$base" agenticos.apkovl.tar.gz > "$work/original.tgz"
bsdtar -xf "$work/original.tgz" -C "$work/input"
if [ -d "$packages" ]; then
    for name in alpine live repository; do
        mkdir "$out/$name"
        cp -R "$packages/$name/." "$out/$name/"
    done
else
    bsdtar -xf "$packages" -C "$out" alpine live repository
fi
version_file=$(realpath "${AGENTICOS_MEDIA_VERSION_FILE:-VERSION}")
[ -s "$out/alpine/main/x86_64/APKINDEX.tar.gz" ] && [ -s "$out/repository/x86_64/Packages.adb" ]
./scripts/package-admin-tools.sh X64
docker run --rm --network none -v "$PWD:/opt/src:ro" -v "$version_file:/opt/src/VERSION:ro" -v "$work/input:/input:ro" \
    -v "$out/live:/live:ro" -v "$work:/output" alpine:3.24.4 sh /opt/src/linux/installer/usb/build-overlay
(cd "$work" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --format newc -cf usb.cpio agenticos-usb.apkovl.tar.gz)
gzip -1c "$work/usb.cpio" > "$out/boot/agenticos-usb.cpio.gz"
cat linux/installer/usb/menu.cfg linux/installer/usb/admin.cfg > "$out/boot/grub/agenticos-usb.cfg"
docker run --rm --platform linux/amd64 --network none -v "$out/alpine/main:/repo:ro" \
    -v "$PWD/linux/installer/usb:/files:ro" -v "$out/efi/boot:/out" alpine:3.24.4 sh -ec '
    echo /repo > /tmp/repos
    apk --no-network --repositories-file /tmp/repos add grub-efi
    cat /files/menu.cfg /files/admin.cfg > /tmp/menu.cfg
    grub-script-check /tmp/menu.cfg
    grub-mkstandalone -O x86_64-efi --locales="" --fonts="" --themes="" \
        --modules="part_gpt part_msdos fat normal regexp test search search_fs_file configfile linux" \
        -o /out/bootx64.efi "boot/grub/grub.cfg=/files/entry.cfg"'
echo "已建立 $out"
