#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64; triple=aarch64;; X64) platform=amd64; triple=x86_64;; *) exit 2;; esac
case "${2:-native}" in native|vm) ;; *) exit 2;; esac
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-webkit.XXXXXX")
id=''
trap 'if [ -n "$id" ]; then docker rm "$id" >/dev/null; fi; rm -rf "$stage"' EXIT
mkdir -p dist "$stage/out"
image="agenticos-webkit:$platform"
mkdir "$stage/engine"
cp linux/webview/Containerfile linux/webview/service.c linux/webview/protocol.h linux/webview/transport.h linux/60-agenticos.conf "$stage/engine/"
# 將原生調色盤與 Web 控制項一起編入引擎，離線及舊 App 均可使用。
{
    awk -F '[(),[:space:]]+' 'BEGIN {print ":root {"}
        /^AOS_COLOR/ {print "--aos-" $3 ": #" $4 ";"}
        /^AOS_METRIC/ {print "--aos-" $3 ": " $4 $5 ";"}
        END {print "}"}' linux/theme.def
    cat linux/webview/controls.css
} | od -An -v -tu1 | awk 'BEGIN {print "static const char system_style[] = {"}
    {for (i=1; i<=NF; i++) printf "%s,", $i; print ""}
    END {print "0};"}' > "$stage/engine/style.h"
cp -R "dist/linux-$1/fonts" "$stage/engine/"
docker build --platform "linux/$platform" -f "$stage/engine/Containerfile" -t "$image" "$stage/engine"
if [ "${2:-native}" = native ]; then
    id=$(docker create --platform "linux/$platform" "$image")
    docker cp "$id:/usr/local/bin/agenticos-webview" "$stage/out/agenticos-webview"
    cp linux/webview/install-native "$stage/out/install-webkit"
    archive="dist/AgenticOS-WebKit-$1.tar.gz"
else
    # 向穩定套件庫解析客體核心，避免沿用容器快取的舊修補版本。
    docker build --platform "linux/$platform" --no-cache-filter build -f linux/webview/vm/Kernel.Containerfile --output "type=local,dest=$stage/out" linux/webview/vm
    mkdir "$stage/fs-context"
    cp scripts/image-font-cache linux/webview/vm/guest-init "$stage/fs-context/"
    docker build --platform "linux/$platform" -f linux/webview/vm/Image.Containerfile --build-arg "ENGINE=$image" --output "type=local,dest=$stage/out" "$stage/fs-context"
    host="agenticos-web-emulator:$platform"
    docker build --platform "linux/$platform" -f linux/webview/vm/Host.Containerfile --build-arg "EMULATOR=qemu-system-$triple" -t "$host" linux/webview/vm
    id=$(docker create --platform "linux/$platform" "$host")
    docker export "$id" > "$stage/host.tar"
    mkdir "$stage/out/host"
    tar -xf "$stage/host.tar" -C "$stage/out/host" lib usr/lib "usr/bin/qemu-system-$triple" usr/bin/slirp4netns usr/share/qemu
    trainer="$stage/trainer"
    mkdir -p "$trainer/linux/webview/vm" "$trainer/tests"
    cp -R linux/webview/vm/cache "$trainer/linux/webview/vm/"
    cp linux/webview/vm/init linux/webview/vm/start "$trainer/linux/webview/vm/"
    cp linux/webview/protocol.h "$trainer/linux/webview/"
    cp tests/webview_smoke.c tests/webview_shader_*.h "$trainer/tests/"
    cp -R tests/webview_graphics "$trainer/tests/"
    docker build --platform "linux/$platform" --build-arg "BASE=$host" -t "agenticos-web-trainer:$platform" \
        -f "$trainer/linux/webview/vm/cache/Containerfile" "$trainer"
    sh linux/webview/vm/cache/package "$stage" "$platform" "$triple"
    if [ "$1" = ARM64 ]; then sh linux/webview/vm/package-p10-kernel "$stage/out"; fi
    cp linux/webview/vm/start "$stage/out/start"
    archive="dist/AgenticOS-WebView-VM-$1.tar.gz"
fi
echo "$triple" > "$stage/out/architecture"
(cd "$stage/out" && if command -v sha256sum >/dev/null; then hash=sha256sum; else hash='shasum -a 256'; fi
find . -type f ! -name SHA256SUMS -exec $hash {} + | LC_ALL=C sort > SHA256SUMS)
COPYFILE_DISABLE=1 tar -cf "$stage/payload.tar" -C "$stage/out" .
gzip -1c "$stage/payload.tar" > "$archive.new"
mv -f "$archive.new" "$archive"
