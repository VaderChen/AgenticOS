#!/bin/sh
# Zig 不追蹤 .incbin 讀入的檔案。將所有嵌入檔的內容摘要納入組譯快取鍵。
set -eu
cd "$(dirname "$0")/.."
triple=$1
output=$2
shift 2
digest() {
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$@"; else shasum -a 256 "$@"; fi
}
files=$(sed -n 's/.*\.incbin "\([^"]*\)".*/\1/p' linux/shell/assets.S)
[ -n "$files" ]
set -f
hashes=$(IFS='
'
    digest $files)
hash=$(printf '%s\n' "$hashes" | digest)
zig cc -target "$triple-linux-musl" -iquote build "$@" -DASSETS_SHA256="\"${hash%% *}\"" -c linux/shell/assets.S -o "$output"
