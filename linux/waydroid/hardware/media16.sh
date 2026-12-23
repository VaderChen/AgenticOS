#!/bin/bash
# 在測試版使用同代的 64 位元媒體服務，不變更已簽署的 APEX。
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd)
W=$2
src=$1
donor=$3
mkdir -p "$W/media"/{headers,info}
cd "$W/media"
debugfs -R 'cat /system/build.prop' "$donor" >info/build.prop
grep -qx 'ro.build.version.sdk=36' info/build.prop
debugfs -R 'dump /system/apex/com.android.media.swcodec.apex swcodec.apex' "$src/system.img"
bsdtar -xOf swcodec.apex apex_payload.img >swcodec.img
(
    cd info
    for lib in codec2_soft_common codec2_vndk codec2 utils stagefright_foundation c++; do
        debugfs -R "dump /lib64/lib$lib.so lib$lib.so" ../swcodec.img
        test -s "lib$lib.so"
    done
    for lib in libmediaplayerservice libresourcemanagerservice libstagefright_httplive libstagefright_wfd libdatasource libstagefright; do
        debugfs -R "dump /system/lib64/$lib.so $lib.so" "$donor"
    done
    debugfs -R 'dump /system/bin/mediaserver aos-mediaserver' "$donor"
    for f in aos-mediaserver libmediaplayerservice.so libresourcemanagerservice.so libstagefright_{httplive,wfd}.so libdatasource.so libstagefright.so; do
        file "$f" | grep -q 'ELF 64-bit.*ARM aarch64'
        install -m 755 "$f" "$W/bin/$f"
    done
)
cd headers
while read -r repo dir name; do
    mkdir -p "$name"
    if [[ ! -s "$name.tar.gz" ]]; then
        curl -fsSL --max-time 120 --retry 2 \
          "https://android.googlesource.com/platform/$repo/+archive/refs/heads/android16-qpr2-release/$dir.tar.gz" -o "$name.tmp"
        mv "$name.tmp" "$name.tar.gz"
    fi
    bsdtar -xf "$name.tar.gz" -C "$name"
done < "$H/headers16.txt"
aarch64-linux-android35-clang -O2 -fPIC -shared -Iaudio -Iinclude_all -Icutils -Isystem \
    -Inativebase -Inativewindow -Iarect "$H/audio.c" -ldl -llog -Wl,--no-undefined,-z,max-page-size=16384 \
    -o "$W/bin/audio.agentic.so"
xcrun clang -O2 -fobjc-arc -framework Foundation -framework AudioToolbox -framework AVFoundation \
    -framework CoreAudio "$H/audio.m" -o "$W/bin/aos-audio"
for typ in avc hevc; do
    hevc=0
    if [[ $typ == hevc ]]; then hevc=1; fi
    aarch64-linux-android35-clang++ -std=c++17 -O2 -fno-exceptions -fno-rtti -include "$W/info/config.h" \
        -D__ANDROID_VNDK__ -Ic2 -Icomponents -Ivndk -Ibase -Ilog -Isystem -Icutils -Iutils -Ibinder/include \
        -Imodfoundation -Inativebase -Iinclude_all -Inativewindow -Iarect -Ibinder2 -Wno-deprecated-declarations \
        '-D_LIBCPP_VERBOSE_ABORT(...)=__builtin_abort()' -fPIC -shared -nostdlib++ -DHEVC="$hevc" \
        -DORIGINAL="\"libaos_sw_$typ.so\"" -DAOS_APEX "$H/codec.cpp" -L../info \
        -lcodec2_soft_common -lcodec2_vndk -lcodec2 -lutils -lstagefright_foundation -lc++ -ldl -llog \
        -Wl,--no-undefined,-z,nodelete,-z,max-page-size=16384,-soname,libcodec2_soft_${typ}dec.so \
        -o "$W/bin/libaos_$typ.so"
    llvm-strip "$W/bin/libaos_$typ.so"
done
xcrun clang++ -std=c++17 -O2 -fobjc-arc -framework Foundation -framework CoreMedia \
    -framework CoreVideo -framework VideoToolbox "$H/video.mm" -o "$W/bin/aos-video"
