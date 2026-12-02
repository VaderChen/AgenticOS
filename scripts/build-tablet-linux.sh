#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
public_ota=false
if [ "${1:-}" = --public-ota ]; then public_ota=true; shift; fi
if [ "$#" -ne 8 ]; then
    echo '用法：build-tablet-linux.sh <板型> <原廠 boot.img> <原廠 recovery.img> <實機 recovery ID> <Alpine ARM64 tar.gz> <官方 SHA256> <本機救援目錄> <新映像>' >&2
    exit 2
fi
board=$1; boot=$2; recovery=$3; device_id=$4; alpine=$5; expected=$6; kit=$7; out=$8
case "$board" in ''|.*|*[!A-Za-z0-9_.-]*) exit 2;; esac
profile="ota/boards/$board.json"
[ "$(jq -r .arch "$profile")" = ARM64 ]
[ "$(shasum -a 256 "$alpine" | awk '{print $1}')" = "$expected" ] || { echo 'Alpine 根檔案系統校驗失敗' >&2; exit 1; }
test -x dist/agenticos-update && test -x dist/recovery-update-ARM64
test -f "$kit/release-keys/release.pub"
if ! "$public_ota"; then test -s "$kit/access/console-password" && test -f "dist/$board-storage.id"; fi
test -f build/font.bin && test ! -e "$out"
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-tablet.XXXXXX")
trap 'rm -rf "$work"' EXIT
root="$work/root"
mkdir -p "$root"
bsdtar --no-same-owner --no-xattrs -xpf "$alpine" -C "$root"
mkdir -p "$root/agenticos" "$root/usr/share/tablet" "$root/cache" "$root/usr/share/licenses/unifont"
install -m 644 assets/GPL-2.0.txt assets/NOTICE.txt "$root/usr/share/licenses/unifont/"
install -m 644 build/font.bin "$root/usr/share/tablet/font.bin"
install -m 755 dist/recovery-update-ARM64 "$root/agenticos/update"
install -m 644 "$profile" "$root/agenticos/board.json"
install -m 644 "$kit/release-keys/release.pub" "$root/agenticos/release.pub"
if "$public_ota"; then touch "$root/etc/tablet-ota"; else install -m 644 "dist/$board-storage.id" "$root/agenticos/storage.id"; fi
install -m 755 ota/linux/tablet/init "$root/init"
for name in tablet-storage tablet-usb tablet-getty; do install -m 755 "ota/linux/tablet/$name" "$root/sbin/$name"; done
install -m 755 ota/linux/tablet/tablet-install-root "$root/usr/sbin/tablet-install-root"
install -m 644 ota/linux/tablet/inittab "$root/etc/inittab"
if [ -f "ota/boards/$board.rotation" ]; then
    install -m 644 "ota/boards/$board.rotation" "$root/etc/tablet-rotation"
fi
printf 'BOARD=%s\n' "$board" > "$work/tablet-board"
install -m 644 "$work/tablet-board" "$root/etc/tablet-board"
printf '\nttyGS0\n' >> "$root/etc/securetty"
printf 'Alpine Linux %s  |  %s  |  USB console\n' "$(cat "$root/etc/alpine-release")" "$board" > "$root/etc/issue"
ssl=${OPENSSL:-openssl}
if "$public_ota"; then printf '!\n' > "$work/hash"; else "$ssl" passwd -6 -stdin < "$kit/access/console-password" > "$work/hash"; fi
awk -F: -v OFS=: 'NR==FNR{hash=$0;next} $1=="root"{$2=hash} {print}' "$work/hash" "$root/etc/shadow" > "$work/shadow"
install -m 600 "$work/shadow" "$root/etc/shadow"
zig cc -target aarch64-linux-musl -O2 -static -s -std=c11 -Wall -Wextra -Werror ota/linux/tablet/tablet-control.c -o "$root/usr/sbin/tablet-control"
(cd "$root" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --no-xattrs --no-mac-metadata --format=newc -cf "$work/root.cpio" .)
gzip -n -c "$work/root.cpio" > "$work/initramfs.gz"
dist/agenticos-update linux-boot "$boot" "$recovery" "$device_id" "$work/initramfs.gz" "$work/unsigned.img"
dist/agenticos-update sign-boot "$work/unsigned.img" "$kit/release-keys/boot-owner.pk8" "$kit/release-keys/boot-owner.der" "$out"
[ "$(wc -c < "$out")" -le "$(jq -r .boot_bytes "$profile")" ] || { rm -f "$out"; echo '映像超過板型的 boot 容量' >&2; exit 1; }
shasum -a 256 "$out"
