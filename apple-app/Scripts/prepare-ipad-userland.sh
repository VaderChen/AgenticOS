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
cp "$app/Userland/arm64-font-raster.h" "$engine/agenticos-font-raster.h"
cp "$app/Userland/arm64-font-bitmap.h" "$engine/agenticos-font-bitmap.h"
cp "$app/Userland/arm64-icon-stroke.h" "$engine/agenticos-icon-stroke.h"
cp "$app/Userland/arm64-edge-slot.h" "$engine/agenticos-edge-slot.h"
cp "$app/Userland/arm64-coverage-tail.h" "$engine/agenticos-coverage-tail.h"
cp "$app/../linux/icon-stroke.h" "$engine/agenticos-linux-icon-stroke.h"
(
    stb="$app/../linux/third_party"
    digest=428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
    header="$stb/stb_truetype.h"
    if ! printf '%s  %s\n' "$digest" "$header" | shasum -a 256 -c --status 2>/dev/null; then
        incoming=$(mktemp "$stb/stb-truetype.XXXXXX")
        trap 'rm -f "$incoming"' EXIT
        revision=$(cat "$stb/STB-REVISION")
        curl -fLsS --retry 2 "https://raw.githubusercontent.com/nothings/stb/$revision/stb_truetype.h" -o "$incoming"
        printf '%s  %s\n' "$digest" "$incoming" | shasum -a 256 -c
        mv "$incoming" "$header"
    fi
    cp "$header" "$engine/agenticos-stb_truetype.h"
)
# 在獨立索引處理有先後關係的補丁，已套用過的舊版也可以直接更新。
(
    cd "$engine"
    scratch=$(mktemp -d "$build/patch-series.XXXXXX")
    trap 'rm -r "$scratch"' EXIT
    export GIT_INDEX_FILE="$scratch/index"
    git read-tree HEAD
    git add -u
    original=$(git write-tree)
    series="unicorn-tci-loads unicorn-tci-call unicorn-tci-constants unicorn-arm64-registers unicorn-arm64-bulk unicorn-arm64-glyph-row unicorn-arm64-edge-clear unicorn-tci-literal-call unicorn-tci-data-pages unicorn-tci-alu unicorn-tci-pairs unicorn-arm64-draw-registers unicorn-tci-dispatch unicorn-tci-arm64-arithmetic unicorn-arm64-pair-runs unicorn-arm64-coverage-neon unicorn-apple-tci-buffer unicorn-arm64-vector-rows unicorn-arm64-bold-row unicorn-arm64-font-raster unicorn-arm64-icon-stroke unicorn-arm64-edge-slot unicorn-arm64-coverage-tail unicorn-arm64-glyph-span unicorn-tci-packed-abs unicorn-tci-linux-clocks"
    reverse=""
    for name in $series; do reverse="$name $reverse"; done
    for name in $reverse; do
        changes="$app/Userland/patches/$name.patch"
        if git apply --cached --reverse --check "$changes" 2>/dev/null; then
            git apply --cached --reverse "$changes"
        fi
    done
    for name in $series; do git apply --cached "$app/Userland/patches/$name.patch"; done
    git diff --cached --binary "$original" >"$scratch/delta"
    if [ -s "$scratch/delta" ]; then git apply "$scratch/delta"; fi
)
sdk=$(xcrun --sdk iphoneos --show-sdk-path)
ARCHFLAGS='-arch arm64' cmake -S "$engine" -B "$build/unicorn-ios" -G Ninja \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON \
    -DUNICORN_ARCH=aarch64 -DUNICORN_TCG_INTERPRETER=ON -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF
cmake --build "$build/unicorn-ios" --parallel 8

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
mkdir -p "$temp/runtime/unicorn" "$temp/guest" "$temp/Unicorn.framework" "$temp/root"
for package in "$mac"/*.apk; do
    "$mac/extractor/apk" --keys-dir "$mac/keys" verify "$package"
    "$mac/extractor/apk" --keys-dir "$mac/keys" extract --no-chown --destination "$temp/root" "$package"
done
COPYFILE_DISABLE=1 bsdtar --format ustar -czf "$temp/guest/rootfs.tar.gz" -C "$temp/root" .
openssl rsa -pubin -in "$mac/keys/package.rsa.pub" -RSAPublicKey_out -outform DER -out "$temp/guest/ota-public.der"
cp "$app/Userland/"*.py "$temp/runtime/"
rsync -a --exclude lib --exclude include --exclude __pycache__ "$mac/unicorn/" "$temp/runtime/unicorn/"
cp "$build/unicorn-ios/libunicorn.2.dylib" "$temp/Unicorn.framework/Unicorn"
install_name_tool -id '@rpath/Unicorn.framework/Unicorn' "$temp/Unicorn.framework/Unicorn"
cp "$engine/COPYING" "$temp/runtime/unicorn/COPYING"

/usr/bin/python3 - "$mac" "$temp" <<'PY'
import hashlib
import json
import plistlib
import tarfile
import sys
from pathlib import Path

mac, staged = map(Path, sys.argv[1:])
release = json.loads((mac / 'linux-release.json').read_text())
release['rootfsSHA256'] = hashlib.sha256((staged / 'guest/rootfs.tar.gz').read_bytes()).hexdigest()
(staged / 'guest/linux-release.json').write_text(json.dumps(release, sort_keys=True) + '\n')
# 換版時保留已驗證的舊桌面 ELF，供之後建置時重新比對原生加速指令。
def retain_previous_desktop():
    previous = mac.parent / "iPadUserland/guest"
    manifest = previous / "linux-release.json"
    if not manifest.is_file():
        return
    old = json.loads(manifest.read_text())
    if old["desktopSHA256"] == release["desktopSHA256"]:
        return
    archive = previous / "rootfs.tar.gz"
    if hashlib.sha256(archive.read_bytes()).hexdigest() != old["rootfsSHA256"]:
        raise ValueError("舊資料包雜湊不符")
    with tarfile.open(archive, "r:gz") as files:
        member = files.getmember("./opt/agenticos/agenticos-desktop")
        if not member.isfile():
            raise ValueError("舊桌面不是一般檔案")
        elf = files.extractfile(member).read()
    digest = hashlib.sha256(elf).hexdigest()
    if digest != old["desktopSHA256"]:
        raise ValueError("舊桌面 ELF 雜湊不符")
    history = mac.parent / "previous-desktops"
    history.mkdir(exist_ok=True)
    saved = staged / "previous-desktop.elf"
    try:
        saved.write_bytes(elf)
        saved.replace(history / (digest + ".elf"))
    finally:
        saved.unlink(missing_ok=True)

try:
    retain_previous_desktop()
except (OSError, ValueError, KeyError, EOFError, TypeError, tarfile.TarError) as error:
    print(f"略過舊桌面的加速資料：{error}", file=sys.stderr)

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
