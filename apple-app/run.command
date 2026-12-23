#!/bin/sh
set -eu

case ${1-} in
    '') rebuild=0 ;;
    --build) rebuild=1 ;;
    --waydroid) rebuild=0 ;;
    -h|--help)
        printf '%s\n' '用法：./run.command [--build | --waydroid]' '在 macOS 開啟 AgenticOS。加上 --build 可先建置最新原始碼。加上 --waydroid 可開啟 ARM64 測試版。'
        exit 0 ;;
    *) printf '%s\n' '用法：./run.command [--build | --waydroid]' >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
    printf '%s\n' '用法：./run.command [--build | --waydroid]' >&2
    exit 2
fi

cd "$(dirname "$0")"
if [ "${1-}" = --waydroid ]; then exec ./Waydroid.command; fi
arch=$(uname -m)
build="$PWD/.build/mac-$arch"
app="$build/Build/Products/Release/AgenticOS.app"

if [ "$rebuild" = 1 ] || [ ! -x "$app/Contents/MacOS/AgenticOS" ] ||
   ! /usr/bin/python3 Scripts/ensure-guest-release.py --check "$app/Contents/Resources/Arm64Userland"; then
    # Finder 開啟的 Terminal 可能未載入套件管理器的路徑。
    export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
    /usr/bin/python3 Scripts/ensure-guest-release.py
    if [ ! -f .build/MesaMetal/macosx/Frameworks/Venus.framework/Venus ] ||
         [ ! -f .build/MesaMetal/mesa-runtime.tgz ]; then
        sh Scripts/prepare-mesa-metal.sh macosx
    fi
    printf '%s\n' '正在建置 AgenticOS macOS App…'
    xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Release \
        -destination "platform=macOS,arch=$arch" -derivedDataPath "$build" \
        -clonedSourcePackagesDirPath "$PWD/.build/apple-source-packages" \
        ARCHS="$arch" CODE_SIGN_IDENTITY=- build
fi

open -a "$app"
