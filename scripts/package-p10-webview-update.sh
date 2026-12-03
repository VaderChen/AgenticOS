#!/bin/sh
# 建立 P10 WebView 的獨立客體核心增量，可套在原版或已裝繪圖快取的相同系統碟。
set -eu
if [ "$#" -ne 4 ]; then
    echo "用法：$0 完整基底目錄 繪圖更新目錄或- 100Hz核心目錄 新套件.tar.gz" >&2
    exit 2
fi
base=$(CDPATH='' cd "$1" && pwd)
overlay=$2
[ "$overlay" = - ] || overlay=$(CDPATH='' cd "$overlay" && pwd)
tick=$(CDPATH='' cd "$3" && pwd)
parent=$(CDPATH='' cd "$(dirname "$4")" && pwd)
output=$parent/$(basename "$4")
[ ! -e "$output" ] || exit 2
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d "$parent/.webview-timer.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/update/p10-tcg"
update=$work/update
hash() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
# 建置配方採用此版 Alpine 核心。發行新版上游核心時重新核對來源及組態。
expected=$(cut -d" " -f1 "$root/linux/webview/vm/p10-kernel-base.sha256")
[ "$(awk '$2=="./kernel"{print $1}' "$base/SHA256SUMS")" = "$expected" ] || {
    echo "請使用與 100 Hz 配方相同的 Alpine 6.18.65 ARM64 基底核心。" >&2; exit 1
}
awk '$2=="./kernel" || $2=="./web.ext4" {print; n++} END {if(n!=2) exit 1}' "$base/SHA256SUMS" > "$update/BASE_SHA256SUMS"
(cd "$base" && hash -c "$update/BASE_SHA256SUMS" >/dev/null)
awk '$2=="./initramfs" {print; n++} END {if(n!=1) exit 1}' "$base/SHA256SUMS" > "$work/check"
(cd "$base" && hash -c "$work/check" >/dev/null)
cp "$tick/kernel" "$update/p10-tcg/kernel"
cp "$tick/initramfs" "$update/p10-tcg/initramfs"
if [ -f "$tick/chrome-initramfs" ]; then
    cp "$tick/chrome-initramfs" "$update/p10-tcg/chrome-initramfs"
fi
if [ "$overlay" = - ]; then
    cp "$base/initramfs" "$update/initramfs"
else
    (cd "$base" && hash -c "$overlay/BASE_SHA256SUMS" >/dev/null)
    awk '$2=="./initramfs"{print;n++} END {if(n!=1) exit 1}' "$overlay/SHA256SUMS" > "$work/check"
    (cd "$overlay" && hash -c "$work/check" >/dev/null)
    base_bytes=$(wc -c < "$base/initramfs")
    head -c "$base_bytes" "$overlay/initramfs" | cmp - "$base/initramfs"
    # 原 initramfs 後面是獨立的 cpio，僅附加引擎與快取，不會帶入舊核心模組。
    tail -c "+$((base_bytes+1))" "$overlay/initramfs" >> "$update/p10-tcg/initramfs"
    cp "$overlay/initramfs" "$update/initramfs"
fi
if ! sh "$root/linux/webview/vm/loader/package" "$base/web.ext4" "$update/p10-tcg/initramfs"; then
    echo 'P10 WebView 將使用 Debian 隨附的動態載入器。' >&2
fi
cp "$root/linux/webview/vm/start" "$update/start"
(cd "$update" && {
    awk '$2!="./start" && $2!="./initramfs" && $2!="./BASE_SHA256SUMS" && $2!~/^\.\/p10-tcg\//' "$base/SHA256SUMS"
    hash ./start ./initramfs ./BASE_SHA256SUMS ./p10-tcg/*
} > "$work/unsorted")
LC_ALL=C sort "$work/unsorted" > "$update/SHA256SUMS"
COPYFILE_DISABLE=1 tar -czf "$work/output" -C "$update" .
mv "$work/output" "$output"
hash "$output"
