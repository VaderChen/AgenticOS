#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) triple=aarch64;; X64) triple=x86_64;; *) exit 2;; esac
out=dist/linux-$1/graphics
gen=build/graphics-$1
mkdir -p "$out" "$gen"
for shader in composite.comp video.comp scene.vert scene.frag; do
    symbol=$(echo "$shader" | tr . _)
    glslangValidator -V --target-env vulkan1.0 --vn "$symbol" -o "$gen/$symbol.h" "linux/graphics/shaders/$shader" >/dev/null
done
inc=${VULKAN_INCLUDE_DIR:-/usr/include}
if [ ! -r "$inc/vulkan/vulkan.h" ]; then
    for path in /opt/homebrew/include /usr/local/include; do
        if [ -r "$path/vulkan/vulkan.h" ]; then inc=$path; break; fi
    done
fi
test -r "$inc/vulkan/vulkan.h"
# 只將 Vulkan 與視訊標頭提供給交叉編譯器，避免混入建置機的 libc。
mkdir -p "$gen/include"
ln -snf "$inc/vulkan" "$gen/include/vulkan"
ln -snf "$inc/vk_video" "$gen/include/vk_video"
# 圖形服務只連結實際使用的函式與資料，桌面端的區域搜尋不會進入驅動程式執行檔。
service_sections="-ffunction-sections -fdata-sections -Wl,--gc-sections"
for abi in musl gnu.2.17; do
    zig cc -target "$triple-linux-$abi" -dynamic -pthread -s -O2 $service_sections -Wall -Wextra -Werror -I"$gen" -I"$gen/include" linux/graphics/gpu.c linux/graphics/damage.c linux/graphics/orb-raster.c linux/graphics/service.c linux/graphics/loader.c -ldl -o "$out/vulkan-${abi%%.*}"
done
if [ "$1" = X64 ]; then
    install -m 755 linux/graphics/vulkan-nvidia "$out/vulkan-nvidia"
fi
if [ "$1" = ARM64 ] && [ -n "${ANDROID_NDK_HOME:-}" ]; then
    host=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
    tmp=$(mktemp -d "$out/.tb-x705f.XXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    payload=linux/graphics/tb-x705f/payload
    sh "$payload" inputs > "$tmp/before"
    # Adreno 506 的原廠驅動需要最佳化後的合成著色器才能建立 Vulkan 管線。
    glslangValidator -V -Os --target-env vulkan1.0 --vn composite_comp \
        -o "$tmp/composite_comp.h" linux/graphics/shaders/composite.comp >/dev/null
    "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$host/bin/aarch64-linux-android28-clang" -O2 $service_sections -pthread -Wall -Wextra -Werror -I"$tmp" -I"$gen" -Ilinux/graphics/tb-x705f/include linux/graphics/gpu.c linux/graphics/damage.c linux/graphics/orb-raster.c linux/graphics/service.c linux/graphics/tb-x705f/loader.c -ldl -o "$tmp/tb-x705f-vulkan"
    zig cc -target aarch64-linux-musl -static -Os -s -Wall -Wextra -Werror linux/graphics/tb-x705f/launch.c -o "$tmp/tb-x705f-launch"
    sh "$payload" record "$tmp" > "$tmp/tb-x705f.sha256"
    sh "$payload" inputs > "$tmp/after"
    cmp "$tmp/before" "$tmp/after"
    mv "$tmp/tb-x705f-vulkan" "$tmp/tb-x705f-launch" "$out/"
    mv "$tmp/tb-x705f.sha256" "$out/"
fi
