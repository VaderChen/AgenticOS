#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64;; X64) platform=amd64;; *) exit 2;; esac
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-network.XXXXXX")
trap 'rm -rf "$stage"' EXIT
docker build --platform "linux/$platform" --output "type=local,dest=$stage" -f linux/network/Containerfile linux/network
mkdir -p "$stage/usr/share/licenses/git"
install -m 644 assets/GPL-2.0.txt "$stage/usr/share/licenses/git/GPL-2.0.txt"
chmod 755 "$stage"
mkdir -p dist
COPYFILE_DISABLE=1 tar -czf "dist/AgenticOS-Network-$1.tar.gz.new" -C "$stage" .
mv "dist/AgenticOS-Network-$1.tar.gz.new" "dist/AgenticOS-Network-$1.tar.gz"
