#!/bin/sh
# 直接使用目前的合成著色器。在 macOS 透過 MoltenVK 測試相同的 Vulkan 程式。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-glass.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
loader=linux/graphics/loader.c
# 測試不會使用 Linux 的 DMA 檔案描述符傳遞。
cat >"$work/platform.h" <<'HEADER'
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#define MSG_CMSG_CLOEXEC 0
#define CMSG_ALIGN __DARWIN_ALIGN32
#endif
HEADER
case "$(uname -s)" in
  Darwin)
    prefix=${HOMEBREW_PREFIX:-$(brew --prefix)}
    export DYLD_LIBRARY_PATH="${MOLTENVK_LIB_DIR:-$prefix/lib}${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
    sed 's/libvulkan\.so\.1/libMoltenVK.dylib/' "$loader" >"$work/loader.c"
    loader=$work/loader.c
    ;;
  *) prefix=/usr ;;
esac
for shader in composite.comp video.comp scene.vert scene.frag; do
  symbol=$(echo "$shader" | tr . _)
  flags=
  if [ "$shader" = composite.comp ] && [ "${OPTIMIZE_SPIRV:-0}" = 1 ]; then flags=-Os; fi
  glslangValidator -V $flags --target-env vulkan1.0 --vn "$symbol" -o "$work/$symbol.h" "linux/graphics/shaders/$shader"
done
"${CC:-cc}" -include "$work/platform.h" -O2 -Wall -Wextra -Werror -pthread -I"$work" -Ilinux/graphics \
  -I"${VULKAN_INCLUDE_DIR:-$prefix/include}" tests/graphics_glass_pixels_smoke.c \
  linux/graphics/gpu.c linux/graphics/damage.c linux/graphics/orb-raster.c "$loader" -ldl -lm -o "$work/glass"
"$work/glass" "$@"
