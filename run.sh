#!/bin/sh
set -eu
cd "$(dirname "$0")"
if [ "${1:-}" = "--linux-desktop" ] || { [ "$#" -eq 0 ] && [ "$(uname -s)" = Linux ]; }; then
    case "$(uname -s)/$(uname -m)" in
        Linux/aarch64|Linux/arm64) arch=ARM64;;
        Linux/x86_64) arch=X64;;
        *) echo "原生桌面需在 X64 或 ARM64 Linux 的 framebuffer 上執行" >&2; exit 2;;
    esac
    [ -x "dist/linux-$arch/agenticos" ] || ./build.sh --linux "$arch"
    cd "dist/linux-$arch"
    exec ./agenticos --linux-desktop
fi
if [ ! -x dist/agenticos ] || ! ./dist/agenticos --version >/dev/null 2>&1; then
    ./build.sh
fi
exec ./dist/agenticos "$@"
