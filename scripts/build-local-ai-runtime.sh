#!/bin/sh
# 建置支援 Qwen4 與 Inkling 的推論引擎，模型權重另行下載。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) platform=arm64;; X64) platform=amd64;; *) exit 2;; esac
output=${2:-"$PWD/dist/linux-$1/local-ai-runtime"}
target=${3:-portable}
case "$platform:$target" in arm64:portable|amd64:portable|amd64:avx2|amd64:cuda) ;; *) exit 2;; esac
revision=1579b02545274244eb159d204218d8dfab37baf0
digest=4dbb399c78926173db017bf6305c2293193d6701def327ecb886790ec8016862
cached="$PWD/build/host/local-ai/llama-v1.1.1.tar.gz"
stage=$(mktemp -d "$TMPDIR/local-ai-runtime.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir "$stage/out"
if [ "$target" = cuda ]; then
    output=${2:-"$PWD/dist/linux-$1/local-ai-cuda"}
    release=b12977
    asset="llama-$release-bin-ubuntu-cuda-13.5-x64"
    cache_dir="$PWD/build/host/local-ai"
    mkdir -p "$cache_dir"
    fetch_cuda_asset() {
        file=$1
        digest=$2
        source="$cache_dir/$file"
        if [ ! -r "$source" ]; then
            curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
                --retry 3 --connect-timeout 15 \
                "https://github.com/ggml-org/llama.cpp/releases/download/$release/$file" -o "$stage/$file"
            printf '%s  %s\n' "$digest" "$stage/$file" | shasum -a 256 -c -
            mv -f "$stage/$file" "$source"
        fi
        printf '%s  %s\n' "$digest" "$source" | shasum -a 256 -c -
        ln "$source" "$stage/$file" 2>/dev/null || cp "$source" "$stage/$file"
    }
    fetch_cuda_asset "$asset.tar.gz" 2681e4e0c6ce86cd6ff90130b830a8afbeeb8da66ecb31003c22fd9b3e12b043
    fetch_cuda_asset "cudart-$asset.tar.gz" 3be25df1d65371c4d7bba014ed12b8c4f2fcc557c3df2202b781503b6b876ba2
    cp linux/installer/local-ai-cuda-run "$stage/"
    docker build --platform linux/amd64 --target cuda --output "type=local,dest=$stage/out" \
        -f linux/installer/local-ai-cuda.Containerfile "$stage"
    printf '%s\n' '1.1.1' > "$stage/out/version"
    mkdir -p "$output"
    cp -R "$stage/out/." "$output/"
    exit 0
fi
mkdir -p "$(dirname "$cached")" "$output"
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
docker build --platform "linux/$platform" --target "$target" --build-arg "JOBS=${AGENTICOS_LLAMA_JOBS:-6}" \
    --output "type=local,dest=$stage/out" -f linux/installer/local-ai-runtime.Containerfile "$stage"
install -m 0755 "$stage/out/llama-server" "$output/llama-server.next"
install -m 0644 "$stage/out/LICENSE" "$output/LICENSE.next"
mv -f "$output/llama-server.next" "$output/llama-server"
mv -f "$output/LICENSE.next" "$output/LICENSE"
printf '%s\n' '1.1.1' > "$output/version.next"
mv -f "$output/version.next" "$output/version"
