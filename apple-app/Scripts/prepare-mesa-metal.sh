#!/bin/sh
# 建置 Apple 主機端的 Venus 解碼器及 Linux 客體驅動套件。
set -eu
cd "$(dirname "$0")/.."
app=$PWD
platform=${1:-macosx}
kit="$app/.build/MesaMetal"
recipe="$app/Dependencies/MesaMetal"
revision=ca50e008863837e094747a69974dde3ae148aeaa
patch="$recipe/virgl-apple.patch"
patch_hash=$(shasum -a 256 "$patch" | cut -d ' ' -f 1)
source_dir="$kit/virgl-$revision-$patch_hash"
mkdir -p "$kit/$platform"
case "$platform" in
    iphoneos) asset=ios; slice=ios-arm64; deployment=17.0; system=iOS; arch=arm64
        digest=b5d947b1660e6e9fed40b9cd2387e160aaab9e80b775c0cef7e14059405178c1 ;;
    macosx) asset=macos; slice=macos-arm64_x86_64; deployment=14.0; system=Darwin; arch="arm64;x86_64"
        digest=f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e ;;
    *) exit 2 ;;
esac
if [ ! -d "$source_dir/.git" ]; then
    git init -q "$source_dir"
    git -C "$source_dir" fetch -q --depth 1 https://gitlab.freedesktop.org/virgl/virglrenderer.git "$revision"
    git -C "$source_dir" checkout -q --detach FETCH_HEAD
fi
test "$(git -C "$source_dir" rev-parse HEAD)" = "$revision"
if ! git -C "$source_dir" apply --reverse --check "$patch" 2>/dev/null; then
    git -C "$source_dir" apply "$patch"
fi
archive="$kit/MoltenVK-$asset.tar"
if [ ! -f "$archive" ]; then
    curl -fLsS --retry 2 "https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-$asset.tar" -o "$archive.part"
    mv "$archive.part" "$archive"
fi
printf '%s  %s\n' "$digest" "$archive" | shasum -a 256 -c
sdk="$kit/$platform/sdk"
framework="$sdk/MoltenVK/MoltenVK/dynamic/MoltenVK.xcframework/$slice/MoltenVK.framework"
if [ ! -f "$framework/MoltenVK" ]; then
    mkdir -p "$sdk"
    tar -xf "$archive" -C "$sdk" "MoltenVK/MoltenVK/dynamic/MoltenVK.xcframework/$slice" MoltenVK/LICENSE
fi
build="$kit/$platform/build"
cmake -G Ninja -S "$recipe" -B "$build" -DVIRGL="$source_dir" -DMOLTENVK="$framework/MoltenVK" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_SYSROOT="$platform" -DCMAKE_SYSTEM_NAME="$system" \
    -DCMAKE_OSX_ARCHITECTURES="$arch" -DCMAKE_OSX_DEPLOYMENT_TARGET="$deployment" \
    -DCMAKE_INSTALL_NAME_DIR=@rpath -DCMAKE_BUILD_WITH_INSTALL_NAME_DIR=YES \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=YES '-DCMAKE_INSTALL_RPATH=@loader_path/..;@loader_path/../../..'
cmake --build "$build" --parallel 6
out="$kit/$platform/Frameworks"
mkdir -p "$out" "$kit/licenses"
ditto "$framework" "$out/MoltenVK.framework"
ditto "$build/Venus.framework" "$out/Venus.framework"
python3 - "$out/Venus.framework" "$platform" "$deployment" <<'PLIST'
import plistlib
import sys
from pathlib import Path
folder, platform, minimum = sys.argv[1:]
file = next(p for p in (Path(folder)/'Info.plist', Path(folder)/'Resources/Info.plist') if p.is_file())
values = plistlib.loads(file.read_bytes())
values.update(CFBundleName="Venus", CFBundleVersion="1", CFBundleShortVersionString="1.0",
              CFBundleSupportedPlatforms=["iPhoneOS" if platform == "iphoneos" else "MacOSX"])
values["MinimumOSVersion" if platform == "iphoneos" else "LSMinimumSystemVersion"] = minimum
file.write_bytes(plistlib.dumps(values))
PLIST
cp "$sdk/MoltenVK/LICENSE" "$kit/licenses/MoltenVK.txt"
cp "$source_dir/COPYING" "$kit/licenses/virglrenderer.txt"
python3 "$recipe/guest_runtime.py" "$kit"
