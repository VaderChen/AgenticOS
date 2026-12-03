#!/bin/sh
# 從專案根目錄執行。只操作獨立測試副本，原始產物與來源保持唯讀。
set -eu
out=${1:-dist/linux-ARM64/graphics}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/project/scripts" "$tmp/project/linux" "$tmp/project/build/graphics-ARM64" "$tmp/built"
cp scripts/build-graphics.sh "$tmp/project/scripts/"
cp -R linux/graphics "$tmp/project/linux/"
cp build/graphics-ARM64/composite_comp.h build/graphics-ARM64/scene_vert.h build/graphics-ARM64/scene_frag.h "$tmp/project/build/graphics-ARM64/"
for f in tb-x705f-launch tb-x705f-vulkan tb-x705f.sha256; do cp "$out/$f" "$tmp/built/"; done
cd "$tmp/project"
payload=linux/graphics/tb-x705f/payload
unset ANDROID_NDK_HOME
stage() { sh "$payload" stage "$tmp/built" "$tmp/$1"; }
skip() { stage "$1"; test ! -e "$tmp/$1"; }
stage valid
cmp "$tmp/valid/tb-x705f-launch" "$tmp/built/tb-x705f-launch"
cmp "$tmp/valid/tb-x705f-vulkan" "$tmp/built/tb-x705f-vulkan"

cp "$tmp/built/tb-x705f.sha256" "$tmp/receipt"
rm "$tmp/built/tb-x705f.sha256"
skip missing-receipt
cp "$tmp/receipt" "$tmp/built/tb-x705f.sha256"
mv "$tmp/built/tb-x705f-launch" "$tmp/launcher"
skip missing-launcher
mv "$tmp/launcher" "$tmp/built/tb-x705f-launch"
# 換掉內容但保留檔案時間；時間戳不足以證明來源或二進位一致。
printf 'x' >> "$tmp/built/tb-x705f-vulkan"
touch -r "$tmp/valid/tb-x705f-vulkan" "$tmp/built/tb-x705f-vulkan"
skip changed-worker
cp "$tmp/valid/tb-x705f-vulkan" "$tmp/built/tb-x705f-vulkan"
printf '\n' >> linux/graphics/gpu.c
skip stale-source
echo '通過，未載入 NDK 仍可封裝已驗證的兩個程式；無收據、缺檔、內容變更或已過期時均略過。'

