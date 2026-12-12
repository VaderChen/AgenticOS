#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) arch=arm64;; X64) arch=amd64;; *) exit 2;; esac
output=${2:-dist/linux-$1}
mkdir -p "$output"
# 保留舊版桌面使用的媒體套件路徑，新版將同一外掛裝在系統音訊目錄。
sh ./scripts/build-linux-spatial.sh "$1" "$output/agenticos-media-hrtf.so"
docker build --platform "linux/$arch" -f linux/media/Containerfile --output "type=local,dest=$output" .
