#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64;machine=aarch64;; X64) platform=amd64;machine=x86_64;; *) exit 2;; esac
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-browser.XXXXXX")
trap 'rm -rf "$stage"' EXIT
image=agenticos-chrome:$platform
output=${AGENTICOS_CHROME_OUTPUT_DIR:-dist}
mkdir -p "$output"
# 保留系統相依套件的建置快取，每次封裝仍向簽章套件庫確認 Chrome Stable。
docker build --platform "linux/$platform" --no-cache-filter chrome -t "$image" -f linux/browser/Containerfile linux/browser
mkdir "$stage/fs-context" "$stage/out"
cp scripts/image-font-cache "$stage/fs-context/"
docker build --platform "linux/$platform" --build-arg "ENGINE=$image" --output "type=local,dest=$stage/out" -f linux/browser/Image.Containerfile "$stage/fs-context"
docker build --platform "linux/$platform" --no-cache-filter build --build-arg 'EXTRA_MODULES=virtio_net af_packet 9pnet_virtio 9p' --output "type=local,dest=$stage/out" -f linux/webview/vm/Kernel.Containerfile linux/webview/vm
if ! sh linux/browser/font-cache/package "$machine" "$stage/out"; then
    echo '保留原始 Chrome 系統碟，首次開啟會由瀏覽器建立字型索引。' >&2
fi
echo "$machine" > "$stage/out/architecture"
printf '%s\n' 9p2000.L > "$stage/out/profile-9p"
printf '%s\n' http-v1 > "$stage/out/url-open-v1"
printf '%s\n' aosd1 > "$stage/out/download-export-v1"
printf '%s\n' aosu1 > "$stage/out/upload-stage-v1"
printf '%s\n' aosi1 > "$stage/out/clipboard-image-v1"
printf '%s\n' s16le-48000-2 > "$stage/out/audio-pcm-v1"
printf '%s\n' ecs-v1 > "$stage/out/streaming-webview-v1"
printf '%s\n' ecs-v1 > "$stage/out/streaming-spotify-v1"
(cd "$stage/out" && shasum -a 256 architecture kernel initramfs chrome.ext4 profile-9p url-open-v1 download-export-v1 upload-stage-v1 clipboard-image-v1 audio-pcm-v1 streaming-webview-v1 streaming-spotify-v1 > SHA256SUMS)
COPYFILE_DISABLE=1 tar -cf - -C "$stage/out" . | gzip -1 > "$output/AgenticOS-Chrome-$1.tar.gz.new"
mv "$output/AgenticOS-Chrome-$1.tar.gz.new" "$output/AgenticOS-Chrome-$1.tar.gz"
