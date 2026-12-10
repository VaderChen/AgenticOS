#!/bin/sh
# 從原始碼簽出後執行，下載建置依賴並以專案原始碼產生美術與測試資源。
set -eu
cd "$(dirname "$0")/.."
mkdir -p build assets/fonts/noto assets/boot
tmp=$(mktemp -d "$PWD/build/source-assets.XXXXXX")
trap 'rm -r "$tmp"' EXIT
hash(){ shasum -a 256 "$1" | cut -d' ' -f1; }
fetch(){
    destination=$1 url=$2 digest=$3
    if [ -f "$destination" ] && [ "$(hash "$destination")" = "$digest" ]; then return; fi
    curl -gfLsS --retry 2 "$url" -o "$tmp/download"
    test "$(hash "$tmp/download")" = "$digest" || { echo "校驗失敗：$destination" >&2; exit 1; }
    mv "$tmp/download" "$destination"
}
raw=https://raw.githubusercontent.com
rev=$(cat assets/fonts/noto/REVISION)
while read -r sha file; do
    family=$(printf %s "${file%.ttf}" | tr '[:upper:]' '[:lower:]')
    axes=wght
    [ "$family" != notosans ] || axes=wdth,wght
    fetch "assets/fonts/noto/$file" "$raw/google/fonts/$rev/ofl/$family/${file%.ttf}[$axes].ttf" "$sha"
done < assets/fonts/noto/SHA256SUMS
fetch assets/unifont.hex.gz https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.hex.gz f9c8c7802453f47be02677176aeac2342ee96d354fad7a26cedcce48e68e1d9f
fetch assets/cangjie5.base.dict.yaml "$raw/rime/rime-cangjie/fcb3d7dd94ac1304663d575727d24d8107f6b082/cangjie5.base.dict.yaml" 0b7a801720bbf04cea06c55577c159e2e67b9bbb763bf00026a8520497772799
fetch assets/zhuyin-lexicon.json https://huggingface.co/PrismLive/PrismVoice-TW/resolve/f2ce751a6bd50794c7df4c29d3a49cec4b781b9c/lexicon.json 0b70bde59e385b0387d733fdc095424962171eb6c24ec3197f038a3eda077a6d
fetch linux/third_party/stb_truetype.h "$raw/nothings/stb/$(cat linux/third_party/STB-REVISION)/stb_truetype.h" 428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
md=kernel/third_party/md4c
fetch "$md/md4c.h" "$raw/mity/md4c/release-0.5.3/src/md4c.h" 4efd19bf7ec270691d5b4189f496886e421768a814b5e817eb945aa85e859f18
fetch "$tmp/md4c.c" "$raw/mity/md4c/release-0.5.3/src/md4c.c" f12907817a17ae7d0f6c8d18770df839f187cad5649dd36a475dba0675c5c1f8
patch -s "$tmp/md4c.c" < "$md/freestanding.patch"
test "$(hash "$tmp/md4c.c")" = bc739c7d7a9d0e3853bacc23acd5e53fbb073c1a64d0ca1ce9010be00cd157a9
patch -s "$tmp/md4c.c" < "$md/block-prefix.patch"
test "$(hash "$tmp/md4c.c")" = 908bbb9f6ee222986f184f3aaad071958bc906ee183cd01e245ba433d5704a9a
mv "$tmp/md4c.c" "$md/md4c.c"
hal=linux/graphics/tb-x705f/include/hardware
mkdir -p "$hal"
android=https://android.googlesource.com/platform
fetch "$tmp/hardware.h.b64" "$android/hardware/libhardware/+/android-9.0.0_r61/include/hardware/hardware.h?format=TEXT" d47f55cbaca3b176a65ea9da443eb3fc0c436d735774143776b64e04b6883bbd
openssl base64 -d -A -in "$tmp/hardware.h.b64" -out "$tmp/hardware.h"
patch -s "$tmp/hardware.h" < linux/graphics/tb-x705f/hardware.patch
test "$(hash "$tmp/hardware.h")" = 3fc58de4b3c287ef84a61a095743b3aaffeddac29b43d1fe98d7a90e2e54b701
mv "$tmp/hardware.h" "$hal/hardware.h"
fetch "$tmp/hwvulkan.h.b64" "$android/frameworks/native/+/android-9.0.0_r61/vulkan/include/hardware/hwvulkan.h?format=TEXT" 8df9532655571c04f2ed631992298bec151990557179fc0a7c8a624e46045ac2
openssl base64 -d -A -in "$tmp/hwvulkan.h.b64" -out "$tmp/hwvulkan.h"
test "$(hash "$tmp/hwvulkan.h")" = 5f16023c9edb816f2387b5c890c17dca3df768a8bc0cb74bc3ed263418aa005a
mv "$tmp/hwvulkan.h" "$hal/hwvulkan.h"
node scripts/art/generate.cjs
mkdir -p build/boot-animation/art
cc scripts/art/boot-mark.c $(pkg-config --cflags --libs cairo freetype2) -lm -o "$tmp/render"
"$tmp/render"
ffmpeg -v error -y -framerate 20 -i build/boot-animation/art/frame-%02d.png -vf palettegen -frames:v 1 -update 1 "$tmp/boot-palette.png"
ffmpeg -v error -y -framerate 20 -i build/boot-animation/art/frame-%02d.png -i "$tmp/boot-palette.png" \
    -lavfi 'paletteuse=dither=none:diff_mode=rectangle' -loop 0 "$tmp/agenticos.gif"
mv "$tmp/agenticos.gif" assets/boot/agenticos.gif
