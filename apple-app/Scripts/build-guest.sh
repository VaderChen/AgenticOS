#!/bin/sh
set -eu

source_file=$1
output_file=$2
if [ -n "${AGENTICOS_ZIG:-}" ]; then
    zig=$AGENTICOS_ZIG
elif command -v zig >/dev/null 2>&1; then
    zig=$(command -v zig)
elif [ -x /opt/homebrew/bin/zig ]; then
    zig=/opt/homebrew/bin/zig
else
    echo '找不到 Zig，請安裝 Zig 或設定 AGENTICOS_ZIG。' >&2
    exit 1
fi

mkdir -p "$(dirname "$output_file")"
"$zig" cc -target aarch64-linux-musl -nostdlib -static -no-pie \
    -Wl,-e,_start -Wl,-z,max-page-size=4096 -Wl,--strip-all \
    "$source_file" -o "$output_file"
