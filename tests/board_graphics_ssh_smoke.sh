#!/bin/sh
# 從專案根目錄執行。沿用 OpenSSH 的帳號與主機驗證，只在家目錄暫存測試檔。
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ] || [ "${1#-}" != "$1" ]; then
    echo '用法  sh tests/board_graphics_ssh_smoke.sh 帳號@主機' >&2
    exit 2
fi
host=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
cc=${ANDROID_NDK_HOME:?請指定 Android NDK 目錄}/toolchains/llvm/prebuilt/$host/bin/aarch64-linux-android28-clang
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for shader in composite.comp video.comp scene.vert scene.frag; do
    symbol=$(echo "$shader" | tr . _)
    opt=
    if [ "$shader" = composite.comp ]; then opt=-Os; fi
    glslangValidator -V $opt --target-env vulkan1.0 --vn "$symbol" -o "$tmp/$symbol.h" \
        "linux/graphics/shaders/$shader" >/dev/null
done
"$cc" -O2 -pthread -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -Wl,--gc-sections -Wl,--export-dynamic-symbol=hw_get_module -I"$tmp" \
    -Ilinux/graphics/tb-x705f/include linux/graphics/tb-x705f/loader.c \
    linux/graphics/gpu.c linux/graphics/damage.c linux/graphics/orb-raster.c \
    tests/board_graphics_gralloc.c tests/graphics_gpu_edges_smoke.c -ldl -lm -o "$tmp/check"

check=$(cat <<'REMOTE'
set -eu
umask 077
ulimit -c 0
id
test "$(id -u)" -ne 0
id -Gn | tr " " "\n" | grep -qx render
for node in /dev/kgsl-3d0 /dev/ion; do
    test -c "$node"
    test -r "$node"
    stat -c '%n %U %G %a' "$node"
done
test -w /dev/kgsl-3d0
test ! -w /dev/ion
test ! -w /dev/fb0
work=$(mktemp -d "$HOME/graphics-smoke.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
cat > "$work/check"
chmod 700 "$work/check"
cd "$work"
export LD_LIBRARY_PATH=/system/lib64:/vendor/lib64:/vendor/lib64/egl:/vendor/lib64/hw:/system/lib64/vndk-28:/system/lib64/vndk-sp-28
./check
REMOTE
)
ssh -T "$1" "$check" < "$tmp/check"
