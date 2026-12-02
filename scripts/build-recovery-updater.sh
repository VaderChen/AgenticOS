#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-ARM64}" in
    ARM64) arch=ARM64; target=aarch64-unknown-linux-musl ;;
    X64) arch=X64; target=x86_64-unknown-linux-musl ;;
    *) echo '支援 ARM64 與 X64' >&2; exit 2 ;;
esac
artifacts=${CARGO_TARGET_DIR:-target}
cargo zigbuild --locked --release -p agenticos-update --target "$target" --target-dir "$artifacts"
mkdir -p dist
staging=$(mktemp "dist/recovery-update-$arch.XXXXXX")
trap 'rm -f "$staging"' EXIT
install -m 755 "$artifacts/$target/release/agenticos-update" "$staging"
mv -f "$staging" "dist/recovery-update-$arch"
