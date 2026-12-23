#!/bin/sh
set -eu
/usr/bin/python3 "$SRCROOT/Scripts/ensure-guest-release.py"
source="$SRCROOT/.build/Arm64Userland"
destination="$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH/Arm64Userland"
work=$(mktemp -d "$TARGET_TEMP_DIR/mac-userland.XXXXXX")
trap 'rm -r "$work"' EXIT
/usr/bin/python3 -B "$SRCROOT/Scripts/embed-browser-runtime.py" "$SRCROOT/.build/BrowserRuntime.tar.gz" "$destination" "$work" "$source/extractor/libzstd.1.dylib"
# 在替換舊資源前，先核對能否沿用現有的壓縮檔。
sh "$SRCROOT/Scripts/embed-mesa-metal.sh" "$work/mesa" "$destination"
if [ -d "$destination" ]; then rm -r "$destination"; fi
ditto "$source" "$destination"
openssl rsa -pubin -in "$destination/keys/package.rsa.pub" -RSAPublicKey_out -outform DER -out "$destination/ota-public.der"
cp "$SRCROOT/Userland/"*.py "$destination/"
/usr/bin/python3 "$SRCROOT/Scripts/package-guest-ca.py" "$destination/guest-ca.pem"
cp "$SRCROOT/../linux/voice/spatial-alsa.conf" "$destination/"
# 只在本機明確準備了瀏覽器套件時加入。
if [ -f "$work/BrowserRuntime.tar.gz" ] || [ -f "$work/BrowserRuntime.tar.zst" ]; then
    mv "$work"/BrowserRuntime.* "$destination/"
fi
sh "$SRCROOT/Scripts/prepare-apple-unicorn.sh" macosx
engine="$destination/unicorn/lib/libunicorn.2.dylib"
cp "$SRCROOT/.build/unicorn-tci-mac/libunicorn.2.dylib" "$engine"
cp "$SRCROOT/.build/unicorn-tci/COPYING" "$destination/unicorn/COPYING"
/usr/bin/python3 -B "$SRCROOT/Scripts/embedded_macho.py" "$engine"

# 使用 Xcode 隨附的 Python 和剛封裝的客體模組，避免開窗後才發現不相容的型別或依賴。
LIBUNICORN_PATH="$destination/unicorn/lib" /usr/bin/python3 -I -B - "$destination" <<'PYTHON'
import sys
sys.path.insert(0, sys.argv[1])
from linuxarm64 import run_embedded
PYTHON

# 先核對套件簽章，再為發行版實際使用的 ELF 和字型產生原生加速資料。
mkdir "$work/root"
apk="$destination/extractor/apk"
set -- "$destination/"*.apk
"$apk" --keys-dir "$destination/keys" verify "$@"
"$apk" --keys-dir "$destination/keys" extract --no-chown --destination "$work/root" "$@"
/usr/bin/python3 -B "$SRCROOT/Scripts/installation_catalog.py" "$destination" "$work/root"
/usr/bin/python3 "$SRCROOT/Scripts/prepare-orb-blitter.py" "$work/root" \
    "$destination/OrbBlitter.json" "$SRCROOT/.build/previous-desktops"
mv "$work/mesa/"* "$destination/"
/usr/bin/python3 -IB "$SRCROOT/Scripts/runtime_inventory.py" "$destination"
sh "$SRCROOT/Scripts/embed-guest-shell.sh" "$destination"

/usr/bin/python3 -B "$SRCROOT/Scripts/embed-ffmpeg.py" "$TARGET_BUILD_DIR/$CONTENTS_FOLDER_PATH"

# 與桌面共用純計算及 MCP。只封裝原生入口，不在使用者啟動 App 時依賴 Cargo。
(
    cd "$SRCROOT/.."
    export PATH="$HOME/.cargo/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
    # Cargo 同時處理編譯用的動態庫。避免其連結資料因移除符號而失去對齊。
    # 這個獨立程序只透過標準輸入輸出通訊。連結時直接省略匯出表，
    # 避免事後移除符號仍留下預留空間。參數僅套用於此執行檔。
    CARGO_PROFILE_RELEASE_STRIP="${CARGO_PROFILE_RELEASE_STRIP:-none}" \
        cargo rustc --locked --release --bin agenticos-apple-tools --target-dir "$PWD/target" \
        -- -C link-arg=-Wl,-no_exported_symbols
    helper="$TARGET_BUILD_DIR/$CONTENTS_FOLDER_PATH/Helpers/agenticos-apple-tools"
    mkdir -p "$(dirname "$helper")"
    install -m 755 target/release/agenticos-apple-tools "$helper"
    /usr/bin/python3 -B "$SRCROOT/Scripts/embedded_macho.py" --standalone "$helper"
)
