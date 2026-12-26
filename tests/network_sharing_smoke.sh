#!/bin/sh
# 在一次性 Linux 容器驗證，使用實際的安裝路徑。
set -eu
cd "$(dirname "$0")/.."
arch=${1:-ARM64}
case "$arch" in ARM64) platform=arm64;; X64) platform=amd64;; *) exit 2;; esac
docker run --rm --platform "linux/$platform" \
    -v "$PWD/linux/system/share-network-tools:/opt/agenticos/share-network-tools:ro" \
    -v "$PWD/dist/linux-$arch/sparse-image:/opt/agenticos/sparse-image:ro" \
    alpine:3.24.4 sh -eu -c '
    root=/var/lib/agenticos-dev/network-tools
    a="$root/$(printf "%064d" 1)"
    b="$root/$(printf "%064d" 2)"
    mkdir -p "$a" "$b"
    printf shared >"$a/shared file"
    touch -t 202101010000 "$a/shared file"
    for f in "shared file" changed mode timestamp hardlink; do
        [ -f "$a/$f" ] || cp -p "$a/shared file" "$a/$f"
        cp -p "$a/$f" "$b/$f"
    done
    printf change >"$b/changed"
    touch -r "$a/changed" "$b/changed"
    chmod 600 "$b/mode"
    touch -t 202001010000 "$b/timestamp"
    ln "$b/hardlink" "$b/other-name"
    ln -s "$a/shared file" "$b/link"
    ln -s "$a/shared file" "$a/link"
    mkdir "$root/.install.pending"
    cp -p "$a/shared file" "$root/.install.pending/shared file"
    /opt/agenticos/share-network-tools
    [ "$a/shared file" -ef "$b/shared file" ]
    for f in changed mode timestamp hardlink; do [ ! "$a/$f" -ef "$b/$f" ]; done
    [ "$b/hardlink" -ef "$b/other-name" ] && [ -L "$b/link" ]
    [ ! "$root/.install.pending/shared file" -ef "$a/shared file" ]
    /opt/agenticos/share-network-tools
    [ "$(stat -c %h "$a/shared file")" = 2 ]
    '
