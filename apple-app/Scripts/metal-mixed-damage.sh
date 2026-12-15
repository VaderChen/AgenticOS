#!/bin/sh
# 用相同場景交錯量測兩版。可用第一個參數傳入修改前的 damage.c。
set -eu
base=${1:-}
case "$base" in ""|/*) ;; *) base="$PWD/$base" ;; esac
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-mixed.XXXXXXXX")
trap 'rm -f "$work/regions.air" "$work/default.metallib" "$work/damage.o" "$work/old" "$work/new"; rmdir "$work"' EXIT
xcrun -sdk macosx metal -c Native/iPadGraphics.metal -o "$work/regions.air"
xcrun -sdk macosx metallib "$work/regions.air" -o "$work/default.metallib"
frameworks="$(xcode-select -p)/Library/Frameworks"
build() {
  src=$1
  version=$2
 xcrun clang -O2 -I../linux/graphics -x c -c "$src" -o "$work/damage.o"
 xcrun clang -INative -O2 -fobjc-arc -F"$frameworks" -I"$frameworks/Python3.framework/Headers" -framework Foundation -framework Metal -Wl,-dead_strip Scripts/metal-mixed-damage.m "$work/damage.o" ../linux/graphics/orb-raster.c -o "$work/$version"
}
build ../linux/graphics/damage.c new
if [ "$#" -eq 0 ]; then
  "$work/new"
else
  build "$base" old
  for version in old new new old old new new old old new new old old new; do
    "$work/$version" "$version"
  done
fi
