#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
pin=999ff0f103dcb24936e283babb376a697807be1f
arch=${1:-ARM64}
case "$arch" in
    ARM64) platform=linux/arm64 ;;
    X64) platform=linux/amd64 ;;
    SOURCE) platform= ;;
    *) printf '%s\n' '請指定 ARM64、X64 或 SOURCE' >&2; exit 2 ;;
esac
jobs=${AGENTICOS_H3_JOBS:-4}
case "$jobs" in ''|0|*[!0-9]*) printf '%s\n' '平行工作數需為正整數' >&2; exit 2;; esac
cache="${AGENTICOS_H3_BUILD_DIR:-$PWD/build/h3/$pin/$arch}"
source="$cache/source"
work="$cache/work"
mkdir -p "$work" dist
if [ ! -d "$source/.git" ]; then
    git clone --branch 20261201 --single-branch https://github.com/nihui/h3-ncnn-vulkan "$source"
fi
test "$(git -C "$source" rev-parse HEAD)" = "$pin"
git -C "$source" submodule update --init --recursive
if [ "$arch" = SOURCE ]; then
    git -C "$source" ls-files --recurse-submodules -z -- .gitmodules LICENSE README.md src > "$work/sources"
    test -s "$work/sources"
    {
        printf '%s %s\n' "$pin" https://github.com/nihui/h3-ncnn-vulkan
        git -C "$source" submodule status --recursive
    } > "$work/UPSTREAM.txt"
    COPYFILE_DISABLE=1 tar -cf "$work/h3-sources.tar" -C "$source" --null -T "$work/sources"
    COPYFILE_DISABLE=1 tar -rf "$work/h3-sources.tar" -C "$work" UPSTREAM.txt
    gzip -nf "$work/h3-sources.tar"
    output=dist/AgenticOS-H3-20261201-Sources.tar.gz
    install -m 644 "$work/h3-sources.tar.gz" "$output"
    printf '%s\n' "$output"
    exit 0
fi
docker run --rm --platform "$platform" -e H3_JOBS="$jobs" \
    -v "$source:/upstream:ro" -v "$work:/work" -v "$PWD/linux/h3:/support:ro" \
    alpine:3.24.4 sh -ec '
        apk add --no-cache build-base cmake ninja bash coreutils findutils diffutils perl nasm vulkan-headers linux-headers
        if [ ! -f /work/src/CMakeLists.txt ]; then
            cp -R /upstream/src /work/src
        fi
        cmake -S /work/src -B /work/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DH3_CODEC_JOBS=2
        cmake --build /work/build --parallel "$H3_JOBS"
        stage=$(mktemp -d)
        chmod 755 "$stage"
        mkdir "$stage/bin" "$stage/licenses"
        strip --strip-unneeded -o "$stage/bin/h3-ncnn-vulkan" /work/build/h3-ncnn-vulkan
        install -m 755 /support/fetch-model "$stage/fetch-model"
        install -m 644 /support/model-files "$stage/model-files"
        cp /upstream/LICENSE "$stage/licenses/h3-ncnn-vulkan"
        for dependency in libjpeg-turbo libpng libvpx libwebm libwebp ncnn ncnn/glslang opus zlib-ng; do
            mkdir -p "$stage/licenses/$dependency"
            dir="/upstream/src/$dependency"
            find "$dir" -maxdepth 1 -type f \( -name "LICENSE*" -o -name COPYING -o -name PATENTS -o -name README.ijg \) \
                -exec cp {} "$stage/licenses/$dependency/" \;
            if [ -d "$dir/LICENSES" ]; then cp -R "$dir/LICENSES" "$stage/licenses/$dependency/"; fi
        done
        tar -C "$stage" -czf /work/h3-runtime.tar.gz .
    '
output="dist/AgenticOS-H3-20261201-$arch.tar.gz"
install -m 644 "$work/h3-runtime.tar.gz" "$output"
printf '%s\n' "$output"
