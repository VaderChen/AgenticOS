#!/bin/bash
# 僅將實機 slice 及已簽署的執行期元件放進 iPad App。
set -euo pipefail
kit="$SRCROOT/.build/iPadUserland"
python=.build/python-ios/Python.xcframework
if [[ ! -f "$kit/guest/linux-release.json" ]]; then
    printf '%s\n' '缺少 iPad 執行層，請先執行 sh Scripts/prepare-ipad-userland.sh' >&2
    exit 1
fi
cd "$SRCROOT"
/usr/bin/python3 "$SRCROOT/Scripts/ensure-guest-release.py" --fallback "$kit/guest"
app="$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH"
export CODESIGNING_FOLDER_PATH="$app"
export EXPANDED_CODE_SIGN_IDENTITY="${EXPANDED_CODE_SIGN_IDENTITY:--}"
export EXPANDED_CODE_SIGN_IDENTITY_NAME="${EXPANDED_CODE_SIGN_IDENTITY_NAME:-Ad Hoc}"
mkdir -p "$app/Arm64Userland" "$app/LinuxUserland" "$app/Frameworks"
if [[ -f "$SRCROOT/.build/Arm64Userland/linux-release.json" ]]; then
    /usr/bin/python3 "$SRCROOT/Scripts/package-ipad-guest.py" "$SRCROOT/.build/Arm64Userland" "$kit/guest" "$app/Arm64Userland"
else
    rsync -a --delete "$kit/guest/" "$app/Arm64Userland/"
fi
/usr/bin/python3 -B "$SRCROOT/Scripts/installation_catalog.py" "$app/Arm64Userland"
work=$(mktemp -d "$TARGET_TEMP_DIR/ipad-userland.XXXXXX")
trap 'rm -r "$work"' EXIT
/usr/bin/python3 -B "$SRCROOT/Scripts/embed-browser-runtime.py" "$SRCROOT/.build/BrowserRuntime.tar.gz" "$app/LinuxUserland" "$work"
rsync -a --delete "$kit/runtime/" "$app/LinuxUserland/"
cp "$SRCROOT/Userland/"*.py "$app/LinuxUserland/"
/usr/bin/python3 "$SRCROOT/Scripts/package-guest-ca.py" "$app/LinuxUserland/guest-ca.pem"
cp "$SRCROOT/../linux/voice/spatial-alsa.conf" "$app/LinuxUserland/"
# 只在本機明確準備了瀏覽器套件時加入。
if [ -f "$work/BrowserRuntime.tar.gz" ]; then
    mv "$work"/BrowserRuntime.* "$app/LinuxUserland/"
fi
/usr/bin/python3 "$SRCROOT/Scripts/prepare-orb-blitter.py" "$app/Arm64Userland/rootfs.tar.gz" "$app/LinuxUserland/OrbBlitter.json" "$SRCROOT/.build/previous-desktops"
rsync -a --delete --exclude Headers "$python/ios-arm64/Python.framework/" "$app/Frameworks/Python.framework/"
rsync -a --delete "$kit/Unicorn.framework/" "$app/Frameworks/Unicorn.framework/"
for framework in Python Unicorn; do
    codesign --force --sign "$EXPANDED_CODE_SIGN_IDENTITY" --timestamp=none "$app/Frameworks/$framework.framework"
done
. "$python/build/utils.sh"
install_python "$python"

sh "$SRCROOT/Scripts/embed-mesa-metal.sh" "$app/LinuxUserland"
/usr/bin/python3 -IB "$SRCROOT/Scripts/runtime_inventory.py" "$app/LinuxUserland"
