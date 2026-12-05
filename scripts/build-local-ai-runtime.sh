#!/bin/sh
# 建置支援 Qwen4 與 Inkling 的 Alpine musl 引擎，模型權重另行下載。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64;; X64) platform=amd64;; *) exit 2;; esac
output=${2:-"$PWD/dist/linux-$1/local-ai-runtime"}
target=${3:-portable}
case "$platform:$target" in arm64:portable|amd64:portable|amd64:avx2) ;; *) exit 2;; esac
revision=1579b02545274244eb159d204218d8dfab37baf0
digest=4dbb399c78926173db017bf6305c2293193d6701def327ecb886790ec8016862
cached="$PWD/build/host/local-ai/llama-v1.1.1.tar.gz"
mkdir -p "$(dirname "$cached")" "$output"
stage=$(mktemp -d "$TMPDIR/local-ai-runtime.XXXXXX")
trap 'rm -rf "$stage"' EXIT
if [ -r "$cached" ]; then
    cp "$cached" "$stage/llama.tar.gz"
else
    curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
        --retry 3 --connect-timeout 15 "https://codeload.github.com/ggml-org/llama.cpp/tar.gz/$revision" \
        -o "$stage/llama.tar.gz"
fi
printf '%s  %s\n' "$digest" "$stage/llama.tar.gz" | shasum -a 256 -c -
if [ ! -e "$cached" ]; then
    cache_entry=$(mktemp "$cached.XXXXXX")
    cp "$stage/llama.tar.gz" "$cache_entry"
    mv -f "$cache_entry" "$cached"
fi
mkdir "$stage/out"
docker build --platform "linux/$platform" --target "$target" --build-arg "JOBS=${AGENTICOS_LLAMA_JOBS:-6}" \
    --output "type=local,dest=$stage/out" -f linux/installer/local-ai-runtime.Containerfile "$stage"
install -m 0755 "$stage/out/llama-server" "$output/llama-server.next"
install -m 0644 "$stage/out/LICENSE" "$output/LICENSE.next"
mv -f "$output/llama-server.next" "$output/llama-server"
mv -f "$output/LICENSE.next" "$output/LICENSE"
printf '%s\n' '1.1.1' > "$output/version.next"
mv -f "$output/version.next" "$output/version"
