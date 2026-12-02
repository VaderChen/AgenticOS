#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64;; X64) platform=amd64;; *) echo '請指定 ARM64 或 X64' >&2; exit 2;; esac
mkdir -p dist
out="dist/AgenticOS-Toolchain-$1.tar.gz"
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-compiler.XXXXXX")
id=''
trap 'if [ -n "$id" ]; then docker rm "$id" >/dev/null; fi; rm -rf "$stage"' EXIT
# apk 在映像內以 Alpine 的發行金鑰驗證每個套件。
cat > "$stage/Dockerfile" <<'DOCKER'
FROM alpine:3.24.4
RUN apk add --no-cache gcc g++ musl-dev binutils rust cargo && mkdir -p /work && uname -m > /agenticos-architecture
DOCKER
tag="agenticos-toolchain:$platform-3.24.4"
docker build --platform "linux/$platform" -t "$tag" "$stage"
id=$(docker create --platform "linux/$platform" "$tag")
docker export "$id" > "$stage/root.tar"
gzip -1c "$stage/root.tar" > "$out.new"
mv -f "$out.new" "$out"
