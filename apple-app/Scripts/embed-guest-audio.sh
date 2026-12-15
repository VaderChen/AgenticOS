#!/bin/sh
# 建置相容層使用的原生音訊及視訊執行期。
set -eu
case "$PLATFORM_NAME" in
    iphoneos) minimum="-miphoneos-version-min=$IPHONEOS_DEPLOYMENT_TARGET" ;;
    macosx) minimum="-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET" ;;
    *) exit 0 ;;
esac
framework="$TARGET_BUILD_DIR/$FRAMEWORKS_FOLDER_PATH/GuestAudio.framework"
binary_dir=$framework
resources=$framework
if [ "$PLATFORM_NAME" = macosx ]; then
    binary_dir="$framework/Versions/A"
    resources="$binary_dir/Resources"
    mkdir -p "$resources"
    cp "$SRCROOT/../assets/audio/kemar-7.1-v2.bin" "$SRCROOT/Native/MediaSpatial.js" "$resources/"
    ln -sfn A "$framework/Versions/Current"
    ln -sfn Versions/Current/GuestAudio "$framework/GuestAudio"
    ln -sfn Versions/Current/Resources "$framework/Resources"
fi
mkdir -p "$binary_dir"
set --
for architecture in $ARCHS; do set -- "$@" -arch "$architecture"; done
if [ "$PLATFORM_NAME" = macosx ]; then set -- "$@" -framework CoreAudio; fi
if [ "${CONFIGURATION:-}" = Debug ]; then set -- "$@" "$SRCROOT/Scripts/guest-video-smoke.m"; fi
xcrun --sdk "$PLATFORM_NAME" clang "$@" "$minimum" -O2 -fobjc-arc -dynamiclib \
    -install_name '@rpath/GuestAudio.framework/GuestAudio' \
    -framework AudioToolbox -framework AVFoundation -framework VideoToolbox -framework CoreVideo -framework CoreMedia \
    "$SRCROOT/Native/GuestAudio.m" "$SRCROOT/Native/GuestVideo.m" -o "$binary_dir/GuestAudio"
cat > "$resources/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>CFBundleExecutable</key><string>GuestAudio</string>
    <key>CFBundleIdentifier</key><string>dev.agenticos.apple.guestaudio</string>
    <key>CFBundlePackageType</key><string>FMWK</string>
    <key>CFBundleShortVersionString</key><string>1.0</string>
    <key>CFBundleVersion</key><string>1</string>
</dict></plist>
PLIST
codesign --force --sign "${EXPANDED_CODE_SIGN_IDENTITY:--}" --timestamp=none "$framework"
