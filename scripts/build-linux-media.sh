#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
case "${1:-}" in ARM64) arch=arm64;; X64) arch=amd64;; *) exit 2;; esac
output=${2:-dist/linux-$1}
mkdir -p "$output"
docker build --platform "linux/$arch" -f linux/media/Containerfile --output "type=local,dest=$output" linux/media
