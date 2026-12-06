#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in
    ARM64) triple=aarch64 ;;
    X64) triple=x86_64 ;;
    *) exit 2 ;;
esac
version=1.4
checksum=02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584
output=build/zlib-$1
archive=build/host/zlib-$version.tar.gz
if [ -f "$output/libz.a" ] && [ -f "$output/zlib.h" ] && [ -f "$output/zconf.h" ] &&
   [ "$(cat "$output/version" 2>/dev/null || :)" = "$version" ]; then
    exit 0
fi
stage=$(mktemp -d build/.zlib-build.XXXXXX)
trap 'rm -rf "$stage"' EXIT
verify() {
    if command -v sha256sum >/dev/null; then
        printf '%s  %s\n' "$checksum" "$1" | sha256sum -c - >/dev/null
    else
        printf '%s  %s\n' "$checksum" "$1" | shasum -a 256 -c - >/dev/null
    fi
}
if [ ! -f "$archive" ] || ! verify "$archive"; then
    if ! curl -fLsS --retry 2 "https://zlib.net/zlib-$version.tar.gz" -o "$stage/source.tar.gz"; then
        curl -fLsS --retry 2 "https://zlib.net/fossils/zlib-$version.tar.gz" -o "$stage/source.tar.gz"
    fi
    verify "$stage/source.tar.gz"
    mv -f "$stage/source.tar.gz" "$archive"
fi
tar -xzf "$archive" -C "$stage"
source=$stage/zlib-$version
if ! (
    cd "$source"
    export CC="zig cc -target $triple-linux-musl" AR="zig ar" RANLIB="zig ranlib" CFLAGS="-Os"
    ./configure --static --uname Linux && make libz.a
) >"$stage/build.log" 2>&1; then
    cat "$stage/build.log" >&2
    exit 1
fi
mkdir -p "$output"
for file in libz.a zlib.h zconf.h LICENSE; do
    mv -f "$source/$file" "$output/$file"
done
printf '%s\n' "$version" >"$output/version"
