#!/bin/sh
# 以同一版 Unicorn 和原生輔助函式建置 Mac 與 iPad 執行層。
set -eu
cd "$(dirname "$0")/.."
app=$PWD
build="$app/.build"
export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
mkdir -p "$build"

engine="$build/unicorn-tci"
revision=f31e417c7c38701f3ad5d45913016a8e17a5109b
if [ ! -d "$engine/.git" ]; then
    git init -q "$engine"
    git -C "$engine" fetch -q --depth 1 https://github.com/justjake/unicorn.git "$revision"
    git -C "$engine" checkout --quiet FETCH_HEAD
fi
test "$(git -C "$engine" rev-parse HEAD)" = "$revision"
cp "$app/Userland/arm64-image-index-row.h" "$engine/agenticos-image-index-row.h"
cp "$app/Userland/arm64-video-blend-row.h" "$engine/agenticos-video-blend-row.h"
mkdir -p "$engine/agenticos-graphics"
for header in image-scale.h video-blend-row.h video-glass.h protocol.h pixels.h; do
    cp "$app/../linux/graphics/$header" "$engine/agenticos-graphics/$header"
done
cp "$app/Userland/arm64-alpha-mask.h" "$engine/agenticos-alpha-mask.h"
cp "$app/Userland/arm64-backdrop-row.h" "$engine/agenticos-backdrop-row.h"
cp "$app/Userland/arm64-font-raster.h" "$engine/agenticos-font-raster.h"
cp "$app/Userland/arm64-font-bitmap.h" "$engine/agenticos-font-bitmap.h"
cp "$app/Userland/arm64-icon-stroke.h" "$engine/agenticos-icon-stroke.h"
cp "$app/Userland/arm64-edge-slot.h" "$engine/agenticos-edge-slot.h"
cp "$app/Userland/arm64-coverage-tail.h" "$engine/agenticos-coverage-tail.h"
cp "$app/../linux/ui/icon-stroke.h" "$engine/agenticos-linux-icon-stroke.h"
(
    stb="$app/../linux/third_party"
    digest=428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
    header="$stb/stb_truetype.h"
    if ! printf '%s  %s\n' "$digest" "$header" | shasum -a 256 -c --status 2>/dev/null; then
        incoming=$(mktemp "$stb/stb-truetype.XXXXXX")
        trap 'rm -f "$incoming"' EXIT
        revision=$(cat "$stb/STB-REVISION")
        curl -fLsS --retry 2 "https://raw.githubusercontent.com/nothings/stb/$revision/stb_truetype.h" -o "$incoming"
        printf '%s  %s\n' "$digest" "$incoming" | shasum -a 256 -c
        mv "$incoming" "$header"
    fi
    cp "$header" "$engine/agenticos-stb_truetype.h"
)
# 在獨立索引處理有先後關係的補丁，已套用過的舊版也可以直接更新。
(
    cd "$engine"
    scratch=$(mktemp -d "$build/patch-series.XXXXXX")
    trap 'rm -r "$scratch"' EXIT
    export GIT_INDEX_FILE="$scratch/index"
    git read-tree HEAD
    git add -u
    original=$(git write-tree)
    series="unicorn-tci-loads unicorn-tci-call unicorn-tci-constants unicorn-arm64-registers unicorn-arm64-bulk unicorn-arm64-glyph-row unicorn-arm64-edge-clear unicorn-tci-literal-call unicorn-tci-data-pages unicorn-tci-alu unicorn-tci-pairs unicorn-arm64-draw-registers unicorn-tci-dispatch unicorn-tci-arm64-arithmetic unicorn-arm64-pair-runs unicorn-arm64-coverage-neon unicorn-apple-tci-buffer unicorn-arm64-vector-rows unicorn-arm64-bold-row unicorn-arm64-font-raster unicorn-arm64-icon-stroke unicorn-arm64-edge-slot unicorn-arm64-coverage-tail unicorn-arm64-glyph-span unicorn-tci-packed-abs unicorn-tci-linux-clocks unicorn-arm64-rectangle-register unicorn-arm64-backdrop-row unicorn-arm64-alpha-mask unicorn-arm64-image-index-row unicorn-apple-arm64-fpcompare unicorn-apple-flat-ranges unicorn-apple-tlb-pages unicorn-apple-region-release unicorn-apple-active-globals unicorn-apple-cache-info unicorn-tci-span-alignment unicorn-apple-ram-gaps unicorn-apple-restore-order unicorn-arm64-compare unicorn-apple-read-permission"
    reverse=""
    for name in $series; do reverse="$name $reverse"; done
    for name in $reverse; do
        changes="$app/Userland/patches/$name.patch"
        if git apply --cached --reverse --check "$changes" 2>/dev/null; then
            # 暫存索引還原上游原文時保留原有行尾空白，正向套用仍檢查新增內容。
            git apply --cached --reverse --whitespace=nowarn "$changes"
        fi
    done
    for name in $series; do git apply --cached "$app/Userland/patches/$name.patch"; done
    git diff --cached --binary "$original" >"$scratch/delta"
    if [ -s "$scratch/delta" ]; then git apply "$scratch/delta"; fi
)
case "${1:-}" in
iphoneos)
    output="$build/unicorn-ios"
    sdk=$(xcrun --sdk iphoneos --show-sdk-path)
    ARCHFLAGS='-arch arm64' cmake -S "$engine" -B "$output" -G Ninja \
        -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
        -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON \
        -DUNICORN_ARCH=aarch64 -DUNICORN_TCG_INTERPRETER=ON -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF
    ;;
macosx)
    output="$build/unicorn-tci-mac"
    sdk=$(xcrun --sdk macosx --show-sdk-path)
    cmake -S "$engine" -B "$output" -G Ninja \
        -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
        -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON \
        -DUNICORN_ARCH=aarch64 -DUNICORN_TCG_INTERPRETER=ON -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF
    ;;
*) exit 2 ;;
esac
cmake --build "$output" --parallel 8
