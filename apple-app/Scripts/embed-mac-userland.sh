#!/bin/sh
set -eu
/usr/bin/python3 "$SRCROOT/Scripts/ensure-guest-release.py"
source="$SRCROOT/.build/Arm64Userland"
destination="$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/Arm64Userland"
if [ -d "$destination" ]; then rm -r "$destination"; fi
ditto "$source" "$destination"
openssl rsa -pubin -in "$destination/keys/package.rsa.pub" -RSAPublicKey_out -outform DER -out "$destination/ota-public.der"
cp "$SRCROOT/Userland/"*.py "$destination/"
/usr/bin/python3 "$SRCROOT/Scripts/package-guest-ca.py" "$destination/guest-ca.pem"
cp "$SRCROOT/../linux/voice/spatial-alsa.conf" "$destination/"
# 只在本機明確準備了瀏覽器套件時加入。
if [ -f "$SRCROOT/.build/BrowserRuntime.tar.gz" ]; then
    cp "$SRCROOT/.build/BrowserRuntime.tar.gz" "$destination/"
fi
sh "$SRCROOT/Scripts/prepare-apple-unicorn.sh" macosx
engine="$destination/unicorn/lib/libunicorn.2.dylib"
cp "$SRCROOT/.build/unicorn-tci-mac/libunicorn.2.dylib" "$engine"
cp "$SRCROOT/.build/unicorn-tci/COPYING" "$destination/unicorn/COPYING"
codesign --force --sign "${EXPANDED_CODE_SIGN_IDENTITY:--}" "$engine"

# 使用 Xcode 隨附的 Python 和剛封裝的客體模組，避免開窗後才發現不相容的型別或依賴。
LIBUNICORN_PATH="$destination/unicorn/lib" /usr/bin/python3 -I -B - "$destination" <<'PYTHON'
import sys
sys.path.insert(0, sys.argv[1])
from linuxarm64 import run_embedded
PYTHON

# 先核對套件簽章，再為發行版實際使用的 ELF 和字型產生原生加速資料。
work=$(mktemp -d "$TARGET_TEMP_DIR/mac-userland.XXXXXX")
trap 'rm -r "$work"' EXIT
mkdir "$work/root"
apk="$destination/extractor/apk"
set -- "$destination/"*.apk
"$apk" --keys-dir "$destination/keys" verify "$@"
"$apk" --keys-dir "$destination/keys" extract --no-chown --destination "$work/root" "$@"
COPYFILE_DISABLE=1 bsdtar --format ustar -czf "$work/rootfs.tar.gz" -C "$work/root" .
/usr/bin/python3 "$SRCROOT/Scripts/prepare-orb-blitter.py" "$work/rootfs.tar.gz" \
    "$destination/OrbBlitter.json" "$SRCROOT/.build/previous-desktops"
sh "$SRCROOT/Scripts/embed-mesa-metal.sh" "$destination"
sh "$SRCROOT/Scripts/embed-guest-shell.sh" "$destination"

/usr/bin/python3 "$SRCROOT/Scripts/embed-ffmpeg.py" "$TARGET_BUILD_DIR/$CONTENTS_FOLDER_PATH"

# 與桌面共用純計算及 MCP。只封裝原生入口，不在使用者啟動 App 時依賴 Cargo。
(
    cd "$SRCROOT/.."
    export PATH="$HOME/.cargo/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
    cargo build --locked --release --bin agenticos-apple-tools --target-dir "$PWD/target"
    helper="$TARGET_BUILD_DIR/$CONTENTS_FOLDER_PATH/Helpers/agenticos-apple-tools"
    mkdir -p "$(dirname "$helper")"
    install -m 755 target/release/agenticos-apple-tools "$helper"
    codesign --force --sign "${EXPANDED_CODE_SIGN_IDENTITY:--}" "$helper"
)
