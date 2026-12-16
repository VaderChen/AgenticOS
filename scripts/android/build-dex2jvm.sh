#!/bin/sh
# 只在暫存目錄建置，不覆寫原始轉換器或 APK。
set -eu
[ "$#" = 3 ] || { echo "用法  $0 上游原始碼目錄 原始dex2jvm.jar 新建輸出.jar" >&2; exit 2; }
dir=$(CDPATH='' cd "$(dirname "$0")" && pwd)
pkg=io/github/kksimp/dex2jvm
src=$1/runtime/dex2jvm/$pkg/DexConverter.java
check_hash() {
    if command -v sha256sum >/dev/null; then hash=$(sha256sum < "$1")
    else hash=$(shasum -a 256 < "$1"); fi
    [ "${hash%% *}" = "$2" ] || { echo "不支援的檔案版本 $1" >&2; exit 1; }
}
check_hash "$src" 19a0dbb0ebef6c6fde828cc944ef581e00b6a2e142277ab384f2f6f79fd5490e
check_hash "$2" d36147e0b3a2c85caf7261d34cd4923cb24c429cbe082955a6f223863c02e68d
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$src" "$work/DexConverter.java"
patch -d "$work" -p1 < "$dir/dex2jvm-inner-flags.patch"
javac -encoding UTF-8 --release 25 -proc:none -classpath "$2" -d "$work/classes" "$work/DexConverter.java"
cp "$2" "$work/dex2jvm.jar"
jar --update --file "$work/dex2jvm.jar" -C "$work/classes" "$pkg"
[ ! -e "$3" ] && [ ! -L "$3" ] || { echo "輸出已存在 $3" >&2; exit 1; }
(set -C; cat "$work/dex2jvm.jar" > "$3")
