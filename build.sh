#!/bin/sh
set -eu
cd "$(dirname "$0")"
. ./scripts/build-env.sh
if [ "${1:-}" = "--linux" ]; then
    shift
    exec ./scripts/build-linux-desktop.sh "$@"
fi
artifacts=${CARGO_TARGET_DIR:-target}
cargo build --locked --release --bins -p agenticos -p agenticos-update --target-dir "$artifacts"
"$artifacts/release/image-build" "$@"
# 以完整執行檔置換，可在另一個實例正在執行時重建。
install_binary() {
    staging=$(mktemp "$2.XXXXXX")
    if install -m 755 "$1" "$staging" && mv -f "$staging" "$2"; then return 0; fi
    rm -f "$staging"
    return 1
}
install_binary "$artifacts/release/agenticos" dist/agenticos
install_binary "$artifacts/release/agenticos-update" dist/agenticos-update
install_binary "$artifacts/release/dictate" dist/dictate
install_binary "$artifacts/release/smoke" build/agenticos-smoke
