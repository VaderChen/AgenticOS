#!/bin/sh
# 從已校驗的舊 VM 發行物產生小型增量包，只寫入全新的輸出目錄。
set -eu
if [ "$#" -ne 4 ]; then
    echo "用法：$0 ARM64|X64 舊版完整目錄 新版相同架構的服務執行檔 新輸出目錄" >&2
    exit 2
fi
case "$1" in ARM64) arch=aarch64;; X64) arch=x86_64;; *) exit 2;; esac
base=$(CDPATH='' cd "$2" && pwd)
engine=$(CDPATH='' cd "$(dirname "$3")" && pwd)/$(basename "$3")
parent=$(CDPATH='' cd "$(dirname "$4")" && pwd)
dest=$parent/$(basename "$4")
[ ! -e "$dest" ] && [ -x "$engine" ] || exit 2
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
vm=$root/linux/webview/vm
cpu=$(sh "$vm/start" --tcg-cpu "$arch")
work=$(mktemp -d "$parent/.webview-overlay.XXXXXX")
trap 'rm -rf "$work"' EXIT
publish=$work/release
mkdir "$publish" "$work/early" "$work/early/payload" "$work/seed"
hash() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
# 增量發行只會與既有的這三個基底檔合併，其他項目於安裝階段以完整 manifest 校驗。
awk '$2=="./kernel" || $2=="./initramfs" || $2=="./web.ext4" {print; count++}
     END {if(count!=3) exit 1}' "$base/SHA256SUMS" > "$publish/BASE_SHA256SUMS"
(cd "$base" && hash -c "$publish/BASE_SHA256SUMS")
awk '$2 ~ /^\.\/p10-tcg\//' "$base/SHA256SUMS" | LC_ALL=C sort > "$work/expected-tcg"
if [ -s "$work/expected-tcg" ] || [ -d "$base/p10-tcg" ]; then
    (cd "$base" && hash ./p10-tcg/*) > "$work/unsorted"
    LC_ALL=C sort "$work/unsorted" > "$work/current-tcg"
    cmp "$work/expected-tcg" "$work/current-tcg"
fi
cc -std=c11 -O2 -Wall -Wextra -Werror "$root/tests/webview_smoke.c" -o "$work/smoke"
cc -std=c11 -O2 -Wall -Wextra -Werror "$vm/cache/check.c" -o "$work/check"
cp "$engine" "$work/early/payload/engine"
cp "$vm/guest-init" "$work/early/payload/guest-init"
printf '%s\n' "$cpu" > "$work/early/payload/profile"

make_initrd() {
    mode=$1; output=$2
    awk -v frag="$vm/cache/overlay-mounts" -v mode="$mode" '
     /^for fs in / {
        while ((getline text < frag)>0) print text;
        if(mode=="train") {
          print "$bb mount -t tmpfs tmpfs /newroot/mnt";
          print "$bb cp /collector /newroot/mnt/collector"
        }
        inserted=1
     }
     /^exec .*switch_root/ && mode=="train" {
        # 從已帶著色器快取的完整基底訓練時，讓 Mesa 將整套新快取寫入暫存區。
        print "unset AGENTICOS_WEB_CPU MESA_DISK_CACHE_READ_ONLY_FOZ_DBS"
        print "$bb chroot /newroot /bin/sh -c \"/bin/sh /mnt/collector </dev/null >/dev/null 2>&1 &\""
     }
     {print} END {if(!inserted) exit 1}' "$vm/init" > "$work/early/init"
    chmod 755 "$work/early/init"
    (cd "$work/early"; find . -print | LC_ALL=C sort | COPYFILE_DISABLE=1 cpio -o -H newc | gzip -1) > "$work/add.cpio.gz"
    cat "$base/initramfs" "$work/add.cpio.gz" > "$output"
}
cp "$vm/cache/export" "$work/early/collector"
make_initrd train "$work/trainer"
WEBVIEW_CACHE_CHECK="$work/check" sh "$vm/cache/run" "$work/smoke" "$arch" "$cpu" "$base" "$work/trainer" "$work/seed"
"$work/check" "$work/seed/stock.foz" "$work/seed/stock_idx.foz"
if [ "$arch" = aarch64 ]; then "$work/check" "$work/seed/nopt.foz" "$work/seed/nopt_idx.foz"; fi
rm "$work/early/collector"
cp "$work/seed/"*.foz "$work/early/payload/"
if [ "$arch" = aarch64 ]; then cp "$work/seed/nopt-tile-size" "$work/early/payload/"; fi
make_initrd run "$publish/initramfs"
cp "$vm/start" "$publish/start"
sh "$vm/cache/run" "$work/smoke" "$arch" "$cpu" "$base" "$publish/initramfs"
(cd "$publish" && {
    awk '$2!="./initramfs" && $2!="./start" && $2!="./BASE_SHA256SUMS" {print}' "$base/SHA256SUMS"
    hash ./initramfs ./start ./BASE_SHA256SUMS
} > "$work/unsorted")
LC_ALL=C sort "$work/unsorted" > "$publish/SHA256SUMS"
if [ -s "$work/expected-tcg" ]; then
    # 安裝器沿用主機與系統碟；板型專用的核心及開機環境須隨增量包一起提供。
    sh "$root/scripts/package-p10-webview-update.sh" "$base" "$publish" "$base/p10-tcg" "$work/p10.tar.gz"
    mkdir "$work/combined"
    tar -xzf "$work/p10.tar.gz" -C "$work/combined"
    publish=$work/combined
fi
mv "$publish" "$dest"
