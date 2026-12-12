#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in
    ARM64) triple=aarch64 ;;
    X64) triple=x86_64 ;;
    *) exit 2 ;;
esac
target=$triple-unknown-linux-musl
output=${2:-dist/linux-$1/agenticos-spatial-hrtf.so}
mkdir -p "$(dirname "$output")"
# 系統 ALSA 和原生媒體套件使用相同的動態外掛。
RUSTFLAGS="${RUSTFLAGS:+$RUSTFLAGS }-C target-feature=-crt-static -C strip=debuginfo" \
    cargo zigbuild --release --locked --target "$target" -p agenticos-media-hrtf
install -m 644 "${CARGO_TARGET_DIR:-target}/$target/release/libagenticos_media_hrtf.so" "$output"
