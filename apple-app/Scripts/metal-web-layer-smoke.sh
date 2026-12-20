#!/bin/sh
# 使用一般合成管線作為基準，與連續圖層上傳和共用取樣逐像素比對。
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-web-layer.XXXXXXXX")
trap 'rm -f "$work/ui.air" "$work/default.metallib" "$work/damage.o" "$work/check"; rmdir "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/ui.air"
xcrun -sdk macosx metallib "$work/ui.air" -o "$work/default.metallib"
frameworks="$(xcode-select -p)/Library/Frameworks"
xcrun clang -O2 -c ../linux/graphics/damage.c -o "$work/damage.o"
xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" \
    -framework Foundation -framework Metal -Wl,-dead_strip Scripts/metal-web-layer-smoke.m "$work/damage.o" \
    ../linux/graphics/orb-raster.c -o "$work/check"
"$work/check"
