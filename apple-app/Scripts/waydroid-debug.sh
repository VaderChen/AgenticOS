#!/bin/bash
# 專供隔離的 ARM64 開發版，來源 App、發行套件及 OTA 金鑰都保持原狀。
set -euo pipefail
[[ $# == 4 ]] || { echo "用法 $0 Debug.app 新副本.app 桌面ELF 服務ELF" >&2; exit 2; }
test ! -e "$2"
test -f "$1/Contents/MacOS/AgenticOS.debug.dylib"
# 主機和客體都有名為 agenticos 的程式。在複製及簽署之前先核對兩份客體執行檔。
/usr/bin/python3 - "$3" "$4" <<'PY'
from pathlib import Path
import struct, sys
for label, path in zip(("桌面", "服務"), sys.argv[1:]):
    with Path(path).open("rb") as binary:
        header = binary.read(64)
    if (len(header) < 64 or header[:7] != b"\x7fELF\x02\x01\x01"
            or struct.unpack_from("<HH", header, 16) not in ((2, 183), (3, 183))):
        raise SystemExit(f"{label}需要 AArch64 Linux ELF 執行檔，請確認輸入檔案 {path}")
PY
here=$(cd "$(dirname "$0")/.." && pwd)
export ZIG_GLOBAL_CACHE_DIR="$here/../build/zig-cache" ZIG_LOCAL_CACHE_DIR="$here/../build/zigbuild-cache"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ditto "$1" "$2"
app=$(cd "$2" && pwd)
resources="$app/Contents/Resources/Arm64Userland"
apk="$resources/extractor/apk"
packages=("$resources"/agenticos-desktop-*.apk)
[[ ${#packages[@]} == 1 ]]
desktop=${packages[0]}
mkdir "$work/root"
"$apk" --keys-dir "$resources/keys" verify "$resources"/*.apk
"$apk" --keys-dir "$resources/keys" extract --no-chown --destination "$work/root" "$desktop"
install -m 755 "$3" "$work/root/opt/agenticos/agenticos-desktop"
install -m 755 "$4" "$work/root/opt/agenticos/agenticos"
# 測試套件只受這個 Debug 副本信任。一次性金鑰不進入 App。
openssl genrsa -out "$work/waydroid-debug.rsa" 3072 2>/dev/null
openssl rsa -in "$work/waydroid-debug.rsa" -pubout -out "$resources/keys/waydroid-debug.rsa.pub" 2>/dev/null
# 提升隔離版桌面套件修訂號，沿用既有的驗章與原子桌面更新流程。
old=${desktop##*/}
revision=${AGENTICOS_WAYDROID_REVISION:-2}
[[ $revision =~ ^[1-9][0-9]{0,6}$ ]]
version=${old#agenticos-desktop-}
version=${version%-r*}-r$revision.apk
new=agenticos-desktop-$version
"$here/.build/apk-build/src/apk" mkpkg --files "$work/root" --compression deflate:3 \
    --sign-key "$work/waydroid-debug.rsa" --info name:agenticos-desktop --info version:"${version%.apk}" \
    --info arch:aarch64 --info license:LicenseRef-AgenticOS --info "description:AgenticOS ARM64 開發版" -o "$work/desktop.apk"
if [[ "$old" != "$new" ]]; then mv "$desktop" "$work/original.apk"; fi
desktop="$resources/$new"
mv "$work/desktop.apk" "$desktop"
"$apk" --keys-dir "$resources/keys" verify "$desktop"
"$apk" --keys-dir "$resources/keys" extract --no-chown --destination "$work/root" "$resources"/agenticos-fonts-*.apk
/usr/bin/python3 - "$resources/linux-release.json" "$3" "$4" "$old" "$new" <<'PY'
from pathlib import Path
import hashlib, json, sys
manifest=Path(sys.argv[1])
info=json.loads(manifest.read_text())
info["packages"][info["packages"].index(sys.argv[4])] = sys.argv[5]
for key, binary in zip(("desktopSHA256","serviceSHA256"),sys.argv[2:]):
    info[key]=hashlib.sha256(Path(binary).read_bytes()).hexdigest()
manifest.write_text(json.dumps(info)+"\n")
PY
/usr/bin/python3 "$here/Scripts/prepare-orb-blitter.py" "$work/root" "$resources/OrbBlitter.json"
cp "$here"/Userland/{linuxarm64,waydroid}.py "$resources/"
touch "$resources/waydroid-native-layout"
plutil -replace CFBundleIdentifier -string dev.agenticos.apple.waydroidtest "$app/Contents/Info.plist"
codesign -fs - "$app"
