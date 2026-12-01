#!/bin/sh
set -eu
project=$(CDPATH='' cd -- "$(dirname "$0")/.." && pwd -P)
binding=
if [ "${1:-}" = --linux ]; then
    [ "$#" -ge 2 ] || exit 2
    binding=$2
    [ -f "$binding" ] && [ "$(wc -c < "$binding" | tr -d ' ')" -eq 65 ] && LC_ALL=C grep -Eq '^[0-9a-f]{64}$' "$binding" || { echo '請先用 bind-linux 產生裝置指紋檔' >&2; exit 1; }
    shift 2
fi
if [ "$#" -lt 4 ] || [ "$#" -gt 6 ]; then
    echo '用法：prepare-recovery.sh [--linux 裝置指紋檔] <救援根檔案樹> <新的輸出目錄> <板型> <release.pub> [HTTPS 套件網址] [額外的 CA.pem]' >&2
    exit 2
fi
base=$1
out=$2
board=$3
pub=$4
url=${5:-}
ca=${6:-}
case "$board" in ''|*[!A-Za-z0-9_.-]*|.*) echo '板型無效' >&2; exit 2;; esac
case "$url" in ''|https://*) ;; *) echo '更新端點需要 HTTPS' >&2; exit 2;; esac
if [ -z "$binding" ]; then
    [ -f "$base/init.rc" ] && [ ! -L "$base/init.rc" ] || { echo '缺少獨立 recovery 的根 init.rc' >&2; exit 1; }
else
    [ -d "$base/etc" ] && [ ! -L "$base/etc" ] || { echo 'Linux 救援根檔案樹缺少 etc 目錄' >&2; exit 1; }
    [ -f "$project/ota/boards/$board.cache.mount" ]
fi
[ ! -e "$out" ] && [ ! -L "$out" ] || { echo '輸出目錄已存在' >&2; exit 1; }
[ -f "$project/ota/boards/$board.json" ] && [ -f "$project/ota/boards/$board.rc" ]
arch=$(jq -er '.arch | select(. == "ARM64" or . == "X64")' "$project/ota/boards/$board.json")
updater="$project/dist/recovery-update-$arch"
[ -x "$updater" ] || { echo "請先建置 $arch recovery 更新器" >&2; exit 1; }
[ "$(wc -c < "$pub" | tr -d ' ')" = 32 ] || { echo 'release.pub 應為 32 位元組' >&2; exit 1; }
[ -z "$ca" ] || [ -f "$ca" ]
base_abs=$(CDPATH='' cd -- "$base" && pwd -P)
parent=$(CDPATH='' cd -- "$(dirname "$out")" && pwd -P)
case "$parent/" in "$base_abs/"*) echo '請在原始 ramdisk 以外建立輸出目錄' >&2; exit 1;; esac
staging=$(mktemp -d "$parent/.agenticos-recovery.XXXXXXXX")
trap 'rm -rf "$staging"' EXIT
cp -a "$base/." "$staging/"
[ ! -e "$staging/agenticos" ] && [ ! -L "$staging/agenticos" ] || { echo '輸入已包含更新器' >&2; exit 1; }
mkdir -m 755 "$staging/agenticos"
install -m 755 "$updater" "$staging/agenticos/update"
install -m 644 "$project/ota/boards/$board.json" "$staging/agenticos/board.json"
install -m 644 "$pub" "$staging/agenticos/release.pub"
[ -z "$url" ] || printf '%s\n' "$url" > "$staging/agenticos/channel"
[ -z "$ca" ] || install -m 644 "$ca" "$staging/agenticos/ca.pem"
if [ -z "$binding" ]; then
    install -m 644 "$project/ota/boards/$board.rc" "$staging/agenticos/init.rc"
    printf '\nimport /agenticos/init.rc\n' >> "$staging/init.rc"
else
    install -m 644 "$binding" "$staging/agenticos/storage.id"
    for path in etc/systemd etc/systemd/system etc/systemd/system/multi-user.target.wants; do
        [ ! -L "$staging/$path" ] || { echo "系統服務目錄含符號連結 $path" >&2; exit 1; }
        mkdir -p "$staging/$path"
    done
    units="$staging/etc/systemd/system"
    for path in "$units/agenticos-update.service" "$units/multi-user.target.wants/agenticos-update.service"; do
        [ ! -e "$path" ] && [ ! -L "$path" ] || { echo 'Linux 基底已包含同名服務' >&2; exit 1; }
    done
    if [ ! -e "$units/cache.mount" ] && [ ! -L "$units/cache.mount" ]; then
        install -m 644 "$project/ota/boards/$board.cache.mount" "$units/cache.mount"
    fi
    install -m 644 "$project/ota/linux/agenticos-update.service" "$units/agenticos-update.service"
    ln -s ../agenticos-update.service "$units/multi-user.target.wants/agenticos-update.service"
fi
mv "$staging" "$out"
trap - EXIT
echo "已準備 $board 的獨立救援根檔案樹 $out"
