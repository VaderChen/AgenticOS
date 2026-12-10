#!/bin/sh
# 準備 iPad 實機所需的 CPU 解譯器、嵌入式 Python 與已驗證的 Linux 發行套件。
set -eu
cd "$(dirname "$0")/.."
app=$PWD
build="$app/.build"
mkdir -p "$build"
python_archive="$build/python-ios.tar.gz"
python_digest=703ff822529f46edcbcd8b88096b2544f6990f3109ad38b4b4b61bb489a7c1ee
if [ ! -f "$python_archive" ]; then
    curl -fLsS --retry 2 -o "$python_archive.part" \
        https://github.com/beeware/Python-Apple-support/releases/download/3.14-b14/Python-3.14-iOS-support.b14.tar.gz
    mv "$python_archive.part" "$python_archive"
fi
printf '%s  %s\n' "$python_digest" "$python_archive" | shasum -a 256 -c
if [ ! -d "$build/python-ios/Python.xcframework/ios-arm64" ]; then
    mkdir -p "$build/python-ios"
    bsdtar -xf "$python_archive" -C "$build/python-ios"
fi

sh "$app/Scripts/prepare-apple-unicorn.sh" iphoneos
engine="$build/unicorn-tci"

mac="$build/Arm64Userland"
if [ -n "${AGENTICOS_ARM64_REPOSITORY:-}${AGENTICOS_APK_TRUST:-}" ] ||
   ! /usr/bin/python3 - "$mac/linux-release.json" "$app/../VERSION" <<'CHECK'
import json
import sys
from pathlib import Path
manifest, version = map(Path, sys.argv[1:])
try:
    current = json.loads(manifest.read_text()).get("version") == version.read_text().strip()
except (OSError, ValueError):
    current = False
sys.exit(0 if current else 1)
CHECK
then
    sh "$app/Scripts/prepare-arm64-userland.sh"
fi
temp=$(mktemp -d "$build/ipad-resources.XXXXXX")
trap 'rm -r "$temp"' EXIT
mkdir -p "$temp/runtime/unicorn" "$temp/guest" "$temp/Unicorn.framework"
/usr/bin/python3 "$app/Scripts/package-ipad-guest.py" "$mac" "$build/iPadUserland/guest" "$temp/guest"
cp "$app/Userland/"*.py "$temp/runtime/"
rsync -a --exclude lib --exclude include --exclude __pycache__ "$mac/unicorn/" "$temp/runtime/unicorn/"
cp "$build/unicorn-ios/libunicorn.2.dylib" "$temp/Unicorn.framework/Unicorn"
install_name_tool -id '@rpath/Unicorn.framework/Unicorn' "$temp/Unicorn.framework/Unicorn"
cp "$engine/COPYING" "$temp/runtime/unicorn/COPYING"

/usr/bin/python3 - "$temp" <<'PYTHON'
import plistlib
import sys
from pathlib import Path

staged = Path(sys.argv[1])
with (staged / 'Unicorn.framework/Info.plist').open('wb') as metadata:
    plistlib.dump(dict(CFBundleExecutable='Unicorn', CFBundleIdentifier='dev.agenticos.unicorn',
                       CFBundlePackageType='FMWK', CFBundleVersion='2.1.4',
                       CFBundleSupportedPlatforms=['iPhoneOS'], MinimumOSVersion='17.0'), metadata)
binding = staged / 'runtime/unicorn/unicorn_py3/unicorn.py'
line = "        'darwin': 'libunicorn.2.dylib',\n"
source = binding.read_text()
assert source.count(line) == 1
binding.write_text(source.replace(line, line + "        'ios': 'Unicorn',\n"))
PYTHON

mkdir -p "$build/iPadUserland"
rsync -a --delete --exclude /root/ "$temp/" "$build/iPadUserland/"

sh "$app/Scripts/prepare-mesa-metal.sh" iphoneos
