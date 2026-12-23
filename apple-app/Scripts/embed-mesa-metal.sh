#!/bin/sh
# 一般桌面建置將兩個原生 framework 及相同版本的 Linux 驅動一起簽入。
set -eu
kit="$SRCROOT/.build/MesaMetal"
platform="$PLATFORM_NAME"
modules=$1
frameworks="$TARGET_BUILD_DIR/$FRAMEWORKS_FOLDER_PATH"
if [ ! -f "$kit/$platform/Frameworks/Venus.framework/Venus" ] || [ ! -f "$kit/mesa-runtime.tgz" ]; then
    echo "請先執行 sh Scripts/prepare-mesa-metal.sh $platform" >&2
    exit 1
fi
# 舊安裝也可能已有同名封存檔，先依鎖定版本與修補內容核對快取。
python3 "$SRCROOT/Dependencies/MesaMetal/guest_runtime.py" "$kit"
mkdir -p "$modules" "$frameworks"
if [ "$platform" = macosx ] && [ "$#" -ge 2 ]; then
    /usr/bin/python3 -B "$SRCROOT/Scripts/pack_runtime.py" "$kit" "$2" "$modules" \
        "$SRCROOT/.build/Arm64Userland/extractor/libzstd.1.dylib"
else
    cp "$kit/mesa-runtime.tgz" "$kit/mesa-runtime.sha256" "$modules/"
fi
ditto "$kit/licenses" "$modules/mesa-licenses"
for name in MoltenVK Venus; do
    rsync -a --delete --exclude Headers --exclude Modules "$kit/$platform/Frameworks/$name.framework/" "$frameworks/$name.framework/"
    codesign --force --sign "${EXPANDED_CODE_SIGN_IDENTITY:--}" --timestamp=none "$frameworks/$name.framework"
done
