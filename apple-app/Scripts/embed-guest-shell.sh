#!/bin/sh
# 使用 Alpine 發行的 ARM64 BusyBox 為客體提供基本 shell。
set -eu
destination=$1/GuestShell
cache="$SRCROOT/.build/guest-shell"
mkdir -p "$cache" "$destination"
staging=$(mktemp -d "$cache/prepare.XXXXXX")
trap 'rm -r "$staging"' EXIT

fetch() {
    url=$1 name=$2 digest=$3
    if ! printf '%s  %s\n' "$digest" "$cache/$name" | shasum -a 256 -c --status; then
        curl -fLsS --retry 2 "$url" -o "$staging/$name"
        printf '%s  %s\n' "$digest" "$staging/$name" | shasum -a 256 -c
        mv -f "$staging/$name" "$cache/$name"
    fi
}

mirror=https://dl-cdn.alpinelinux.org/alpine/v3.24/main/aarch64
revision=b52cea3aa8201f39769a614bd1a3d422eafc8a1c
fetch "$mirror/busybox-static-1.37.0-r32.apk" static.apk 677be92640c267bb276d96701dbda9c771fcfea7a08a8b7b43d3b2c67e520834
fetch "$mirror/busybox-1.37.0-r32.apk" busybox.apk eaeb4010d202044699cf0d58dcf4359bc05091d30cc32f1697daa984a7ec1d00
fetch https://busybox.net/downloads/busybox-1.37.0.tar.bz2 source.tar.bz2 3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4
fetch "https://codeload.github.com/alpinelinux/aports/tar.gz/$revision" busybox-aports.tar.gz 70b2d8f2bd6d88139c0b9e870a59f6d42b3f2dcbdfcb918f98eb87ac11decd73
bsdtar -xOf "$cache/static.apk" bin/busybox.static > "$destination/busybox"
bsdtar -xOf "$cache/busybox.apk" etc/busybox-paths.d/busybox > "$destination/links"
bsdtar -xOf "$cache/source.tar.bz2" busybox-1.37.0/LICENSE > "$destination/COPYING"
cp "$cache/source.tar.bz2" "$destination/busybox-1.37.0.tar.bz2"
bsdtar -xf "$cache/busybox-aports.tar.gz" -C "$staging" "aports-$revision/main/busybox"
bsdtar -czf "$destination/alpine-busybox-build.tar.gz" -C "$staging/aports-$revision/main" busybox
printf '%s\n' 'BusyBox 1.37.0-r32 (GPL-2.0-only)' \
    'https://busybox.net/downloads/busybox-1.37.0.tar.bz2' \
    "https://gitlab.alpinelinux.org/alpine/aports/-/tree/$revision/main/busybox" \
    > "$destination/source.txt"
