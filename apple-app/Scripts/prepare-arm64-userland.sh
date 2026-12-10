#!/bin/sh
# 建立 macOS App 內可驗證及解包的 ARM64 發行套件資源。
set -eu
cd "$(dirname "$0")/.."
app=$PWD
source_root=$(cd .. && pwd)
build="$app/.build"
python="${AGENTICOS_BUILD_PYTHON:-/usr/bin/python3}"
mkdir -p "$build"
if [ ! -x "$build/linux-arm64-python/bin/python" ]; then
    "$python" -m venv "$build/linux-arm64-python"
fi
python="$build/linux-arm64-python/bin/python"
if ! "$python" -c 'import unicorn; assert unicorn.__version__ == "2.1.4"' >/dev/null 2>&1; then
    "$python" -m pip install 'unicorn==2.1.4'
fi

apk="${AGENTICOS_MAC_APK:-$build/apk-build/src/apk}"
if [ ! -x "$apk" ]; then
    if [ ! -d "$build/apk-tools/.git" ]; then
        git clone --quiet --depth 1 --branch v3.0.8 https://github.com/alpinelinux/apk-tools.git "$build/apk-tools"
    fi
    if ! "$python" -m mesonbuild.mesonmain --version >/dev/null 2>&1; then
        "$python" -m pip install 'meson==1.11.2'
    fi
    "$python" -m mesonbuild.mesonmain setup "$build/apk-build" "$build/apk-tools" \
        -Ddocs=disabled -Dhelp=disabled -Dlua=disabled -Dpython=disabled -Dtests=disabled
    ninja -C "$build/apk-build"
fi

version=$(cat "$source_root/VERSION")
release=$(printf '%s' "$version" | sed 's/ build /-build./')
stem=$(printf '%s' "$version" | sed 's/ build /./')
repository="${AGENTICOS_ARM64_REPOSITORY:-$source_root/dist/OTA/releases/$release/repository/aarch64}"
trust="${AGENTICOS_APK_TRUST:-$source_root/build/host/installer/trust}"
# 同版號的桌面修正使用 APK 修訂號，取數值最大的已簽章版本。
desktop=
latest=-1
for package in "$repository/agenticos-desktop-$stem-r"*.apk; do
    [ -f "$package" ] || continue
    revision=${package##*-r}
    revision=${revision%.apk}
    case "$revision" in ''|*[!0-9]*) continue ;; esac
    if [ "$revision" -gt "$latest" ]; then latest=$revision; desktop=$package; fi
done
set -- "$repository"/agenticos-fonts-*.apk
test -f "$desktop" && test "$#" -eq 1 && test -f "$1"
fonts=$1
temp=$(mktemp -d "$build/arm64-resources.XXXXXX")
trap 'rm -r "$temp"' EXIT
mkdir -p "$temp/keys" "$temp/extractor" "$temp/unpacked"
cp "$trust/package.rsa.pub" "$temp/keys/"
"$apk" --keys-dir "$temp/keys" verify "$desktop" "$fonts"
"$apk" --keys-dir "$temp/keys" extract --no-chown --destination "$temp/unpacked" "$desktop" "$fonts"

cp "$desktop" "$fonts" "$temp/"
cp "$app/Userland/"*.py "$temp/"
unicorn=$($python -c 'import pathlib, unicorn; print(pathlib.Path(unicorn.__file__).parent)')
ditto "$unicorn" "$temp/unicorn"
find "$temp/unicorn" -name __pycache__ -type d -prune -exec rm -r '{}' +
unlink "$temp/unicorn/lib/libunicorn.a"
for license in "$(dirname "$unicorn")"/unicorn-*.dist-info/licenses/*; do
    if [ -f "$license" ]; then cp "$license" "$temp/unicorn/"; fi
done

# APK 解包工具的動態依賴集中在 App 套件內。
apk_lib=$(dirname "$apk")
cp "$apk" "$temp/extractor/apk"
cp "$apk_lib/libapk.3.0.0.dylib" "$temp/extractor/"
for library in $(otool -L "$apk_lib/libapk.3.0.0.dylib" | awk '/\/opt\// {print $1}'); do
    name=$(basename "$library")
    cp "$library" "$temp/extractor/$name"
    chmod u+w "$temp/extractor/$name"
    install_name_tool -id "@loader_path/$name" "$temp/extractor/$name"
    for other in $(otool -L "$temp/extractor/$name" | awk '/\/opt\// {print $1}'); do
        install_name_tool -change "$other" "@loader_path/$(basename "$other")" "$temp/extractor/$name"
    done
    install_name_tool -change "$library" "@loader_path/$name" "$temp/extractor/libapk.3.0.0.dylib"
done
if [ -f "$build/apk-tools/LICENSE" ]; then cp "$build/apk-tools/LICENSE" "$temp/extractor/"; fi
for binary in "$temp/extractor/apk" "$temp/extractor/"*.dylib "$temp/unicorn/lib/libunicorn.2.dylib"; do
    codesign --force --sign - "$binary"
done
"$temp/extractor/apk" --keys-dir "$temp/keys" verify "$desktop" "$fonts"

"$python" - "$temp" "$version" "$(basename "$desktop")" "$(basename "$fonts")" "$source_root/dist/OTA/releases/$release" <<'PY'
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

folder, version, desktop, fonts, published = sys.argv[1:]
root = Path(folder)
binary = root / 'unpacked/opt/agenticos/agenticos-desktop'
service = root / 'unpacked/opt/agenticos/agenticos'
manifest = dict(format=1, systemID='agenticos', systemName='AgenticOS', architecture='arm64',
                launcher='linux-arm64-desktop', version=version,
                desktopSHA256=hashlib.sha256(binary.read_bytes()).hexdigest(),
                serviceSHA256=hashlib.sha256(service.read_bytes()).hexdigest(),
                packages=[desktop, fonts])
# 舊 App 的 OTA 安裝只記得壓縮檔雜湊。以已簽章的同版索引辨識能離線更新的舊修訂。
catalog = Path(published) / 'versions.json'
signature = catalog.with_suffix('.json.sig')
if catalog.is_file() and signature.is_file():
    data = catalog.read_bytes()
    subprocess.run(['openssl', 'dgst', '-sha256', '-verify', root / 'keys/package.rsa.pub',
                    '-signature', signature], input=data, check=True)
    release = next((row for row in json.loads(data)['releases'] if row['version'] == version), {})
    archive = (release.get('apple_userland') or {}).get('sha256', '')
    packages = release.get('packages', {}).get('aarch64', [])
    old = next((p['version'] for p in packages if p['name'] == 'agenticos-desktop'), '')
    stem = version.replace(' build ', '.')
    revision = re.fullmatch(re.escape(stem) + r'-r([0-9]+)', old)
    bundled_revision = int(Path(desktop).stem.rsplit('-r', 1)[1])
    if re.fullmatch('[0-9a-f]{64}', archive) and revision and int(revision.group(1)) < bundled_revision:
        manifest['supersededOTAArchiveSHA256'] = archive
(root / 'linux-release.json').write_text(json.dumps(manifest, sort_keys=True) + '\n', encoding='utf-8')
PY
rm -r "$temp/unpacked"
if [ -d "$build/Arm64Userland" ]; then rm -r "$build/Arm64Userland"; fi
ditto "$temp" "$build/Arm64Userland"

sh "$app/Scripts/prepare-mesa-metal.sh" macosx
