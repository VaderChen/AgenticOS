#!/bin/sh
# 使用已核對的 FFmpeg 原始碼與 nv-codec-headers 建置 x64 桌布解碼器。
set -eu
[ "$#" = 3 ] || { echo '用法  build-wallpaper-nvdec.sh FFmpeg路徑 nv-codec-headers路徑 輸出目錄' >&2; exit 2; }
project=$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)
source=$(CDPATH='' cd "$1" && pwd -P)
headers=$(CDPATH='' cd "$2" && pwd -P)
mkdir -p "$3"
output=$(CDPATH='' cd "$3" && pwd -P)
build=$(mktemp -d "$output/build.XXXXXX")
mkdir "$build/include" "$build/pkgconfig"
ln -s "$headers/include/ffnvcodec" "$build/include/ffnvcodec"
sed "s|^prefix=.*|prefix=$build|" "$headers/ffnvcodec.pc.in" > "$build/pkgconfig/ffnvcodec.pc"
cd "$build"
PKG_CONFIG_PATH="$build/pkgconfig" "$source/configure" \
    --target-os=linux --arch=x86_64 --enable-cross-compile \
    '--cc=zig cc -target x86_64-linux-gnu.2.17' '--ld=zig cc -target x86_64-linux-gnu.2.17' \
    '--ar=zig ar' '--ranlib=zig ranlib' --disable-stripping --disable-doc --disable-programs \
    --disable-network --disable-autodetect --disable-everything --disable-avdevice --disable-avfilter \
    --disable-swscale --disable-swresample --enable-protocol=file --enable-demuxer=mov --enable-parser=h264 \
    --enable-decoder=h264 --enable-hwaccel=h264_nvdec --enable-ffnvcodec --enable-cuda --enable-nvdec
# 交叉標頭若仍列出 glibc 已移除的 sysctl，停用 FFmpeg 的選用查詢。
sed 's/^#define HAVE_SYS_SYSCTL_H 1/#define HAVE_SYS_SYSCTL_H 0/;s/^#define HAVE_SYSCTL 1/#define HAVE_SYSCTL 0/' \
    config.h > config-clean.h
mv config-clean.h config.h
make -j "${JOBS:-4}"
zig cc -target x86_64-linux-gnu.2.17 -dynamic -O2 -s -Wall -Wextra -Werror -DVIDEO_CUDA \
    -I"$build" -I"$source" -I"$build/include" "$project/linux/media/video-decode.c" \
    libavformat/libavformat.a libavcodec/libavcodec.a libavutil/libavutil.a -lm -ldl -pthread \
    -o "$output/agenticos-wallpaper-nvdec"
