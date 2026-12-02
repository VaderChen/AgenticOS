# 在專案根目錄由建置或封裝腳本載入。套件與工具自行指定的目錄仍然有效。
agenticos_storage=${AGENTICOS_BUILD_STORAGE:-"$PWD/build/host"}
mkdir -p "$agenticos_storage"
agenticos_storage=$(CDPATH='' cd "$agenticos_storage" && pwd -P)
case "${TMPDIR:-}" in
    ''|/tmp|/tmp/|/private/tmp|/private/tmp/|/var/folders/*/T|/var/folders/*/T/|/private/var/folders/*/T|/private/var/folders/*/T/)
        TMPDIR="$agenticos_storage/tmp" ;;
esac
: "${CARGO_HOME:=$agenticos_storage/cargo}"
: "${ZIG_GLOBAL_CACHE_DIR:=$agenticos_storage/zig}"
: "${ZIG_LOCAL_CACHE_DIR:=$agenticos_storage/zig-local}"
mkdir -p "$TMPDIR" "$CARGO_HOME" "$ZIG_GLOBAL_CACHE_DIR" "$ZIG_LOCAL_CACHE_DIR"
export TMPDIR CARGO_HOME ZIG_GLOBAL_CACHE_DIR ZIG_LOCAL_CACHE_DIR
unset agenticos_storage
