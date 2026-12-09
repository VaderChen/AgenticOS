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

engine="$build/unicorn-tci"
revision=f31e417c7c38701f3ad5d45913016a8e17a5109b
if [ ! -d "$engine/.git" ]; then
    git init -q "$engine"
    git -C "$engine" fetch -q --depth 1 https://github.com/justjake/unicorn.git "$revision"
    git -C "$engine" checkout --quiet FETCH_HEAD
fi
test "$(git -C "$engine" rev-parse HEAD)" = "$revision"
for name in unicorn-tci-loads unicorn-tci-call unicorn-tci-constants unicorn-arm64-registers unicorn-arm64-bulk unicorn-arm64-glyph-row unicorn-arm64-edge-clear; do
    changes="$app/Userland/patches/$name.patch"
    if git -C "$engine" apply --reverse --check "$changes" 2>/dev/null; then
        continue
    fi
    git -C "$engine" apply "$changes"
done
sdk=$(xcrun --sdk iphoneos --show-sdk-path)
ARCHFLAGS='-arch arm64' cmake -S "$engine" -B "$build/unicorn-ios" -G Ninja \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
    -DUNICORN_ARCH=aarch64 -DUNICORN_TCG_INTERPRETER=ON -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF
cmake --build "$build/unicorn-ios" --parallel 8

mac="$build/Arm64Userland"
if [ ! -f "$mac/linux-release.json" ]; then sh "$app/Scripts/prepare-arm64-userland.sh"; fi
temp=$(mktemp -d "$build/ipad-resources.XXXXXX")
trap 'rm -r "$temp"' EXIT
mkdir -p "$temp/runtime/unicorn" "$temp/guest" "$temp/Unicorn.framework" "$temp/root"
for package in "$mac"/*.apk; do
    "$mac/extractor/apk" --keys-dir "$mac/keys" verify "$package"
    "$mac/extractor/apk" --keys-dir "$mac/keys" extract --no-chown --destination "$temp/root" "$package"
done
COPYFILE_DISABLE=1 bsdtar --format ustar -czf "$temp/guest/rootfs.tar.gz" -C "$temp/root" .
cp "$app/Userland/"*.py "$temp/runtime/"
rsync -a --exclude lib --exclude include --exclude __pycache__ "$mac/unicorn/" "$temp/runtime/unicorn/"
cp "$build/unicorn-ios/libunicorn.2.dylib" "$temp/Unicorn.framework/Unicorn"
install_name_tool -id '@rpath/Unicorn.framework/Unicorn' "$temp/Unicorn.framework/Unicorn"
cp "$engine/COPYING" "$temp/runtime/unicorn/COPYING"

/usr/bin/python3 - "$mac" "$temp" <<'PY'
import hashlib
import json
import plistlib
import sys
from pathlib import Path

mac, staged = map(Path, sys.argv[1:])
release = json.loads((mac / 'linux-release.json').read_text())
release['rootfsSHA256'] = hashlib.sha256((staged / 'guest/rootfs.tar.gz').read_bytes()).hexdigest()
(staged / 'guest/linux-release.json').write_text(json.dumps(release, sort_keys=True) + '\n')
with (staged / 'Unicorn.framework/Info.plist').open('wb') as metadata:
    plistlib.dump(dict(CFBundleExecutable='Unicorn', CFBundleIdentifier='dev.agenticos.unicorn',
                       CFBundlePackageType='FMWK', CFBundleVersion='2.1.4',
                       CFBundleSupportedPlatforms=['iPhoneOS'], MinimumOSVersion='17.0'), metadata)
binding = staged / 'runtime/unicorn/unicorn_py3/unicorn.py'
line = "        'darwin': 'libunicorn.2.dylib',\n"
source = binding.read_text()
assert source.count(line) == 1
binding.write_text(source.replace(line, line + "        'ios': 'Unicorn',\n"))
PY

mkdir -p "$build/iPadUserland"
rsync -a --delete --exclude /root/ "$temp/" "$build/iPadUserland/"

sh "$app/Scripts/prepare-mesa-metal.sh" iphoneos
