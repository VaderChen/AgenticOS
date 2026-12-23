#!/bin/bash
# 在本機使用 Waydroid 的 ABI、NDK 與 AOSP 公開標頭，不重新建置 Android。
set -euo pipefail
if [[ $# != 3 && ( $# != 4 || "$4" != --android16 ) ]]; then
    echo "用法 $0 ARM64映像目錄 建置目錄 ANGLE動態函式庫目錄 [--android16]" >&2
    exit 2
fi
H=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$1" && pwd)
mkdir -p "$2"
W=$(cd "$2" && pwd)
angle=$(cd "$3" && pwd)
NDK="${ANDROID_NDK_HOME:-$HOME/Library/Android/sdk/ndk/27.2.12479018}/toolchains/llvm/prebuilt/darwin-x86_64"
export PATH="$NDK/bin:$PATH"
[[ $(uname -sm) == "Darwin arm64" && -x "$NDK/bin/aarch64-linux-android33-clang++" ]]
for lib in libEGL.dylib libGLESv2.dylib; do
    test -f "$angle/$lib"
    lipo -verify_arch arm64 "$angle/$lib"
done
mkdir -p "$W"/{aosp,info,bin,include,obj}
for name in KHR EGL GLES2 GLES3; do
    ln -sfn "$NDK/sysroot/usr/include/$name" "$W/include/$name"
done
if [[ ${4:-} == --android16 ]]; then
    # 兩版的圖形與媒體 ABI 不同，禁止沿用 Android 13 的 Codec2 或 gralloc 覆蓋檔。
    test ! -e "$W/bin/gralloc.agentic.so"
    debugfs -R 'cat /system/build.prop' "$src/system.img" >"$W/info/build.prop"
    grep -qx 'ro.build.version.sdk=36' "$W/info/build.prop"
    for lib in libhidlbase.so libc++.so;do
        debugfs -R "dump /lib64/$lib $W/info/$lib" "$src/vendor.img"
        test -s "$W/info/$lib"
    done
    sed 's/_LIBCPP_ABI_NAMESPACE __ndk1/_LIBCPP_ABI_NAMESPACE __1/' \
        "$NDK/sysroot/usr/include/c++/v1/__config_site" > "$W/info/config.h"
    grep -q '_LIBCPP_ABI_NAMESPACE __1$' "$W/info/config.h"
    aarch64-linux-android35-clang++ -std=c++17 -O2 -include "$W/info/config.h" -nostdlib++ \
        -fno-exceptions -fno-rtti -Wl,-z,max-page-size=16384 "$H/audio_service.cpp" \
        -L"$W/info" -lhidlbase -lc++ -llog -o "$W/bin/aos-audio-service"
    python3 "$H/generate.py" "$W/include" "$W/obj"
    aarch64-linux-android35-clang++ -std=c++17 -O2 -fPIC -shared -static-libstdc++ -fno-exceptions \
        -DAOS_MESA -fno-rtti -I"$W/obj" "$H/guest.cpp" -Wl,-Bsymbolic,--no-undefined,-soname,libGLES_agentic.so,-z,max-page-size=16384 \
        -llog -ldl -o "$W/bin/libGLES_agentic.so"
    llvm-strip "$W/bin/libGLES_agentic.so" "$W/bin/aos-audio-service"
    if [[ -n ${AGENTICOS_ANDROID16_MEDIA_SYSTEM:-} ]]; then
        donor=$(cd "$(dirname "$AGENTICOS_ANDROID16_MEDIA_SYSTEM")" && pwd)/$(basename "$AGENTICOS_ANDROID16_MEDIA_SYSTEM")
        "$H/media16.sh" "$src" "$W" "$donor"
    elif [[ -f "$W/bin/aos-mediaserver" || -f "$W/bin/aos-video" ]]; then
        echo "請分開使用純繪圖與影音建置目錄" >&2
        exit 2
    fi
else
test ! -e "$W/bin/aos-audio-service"
(
    cd "$W/aosp"
    while read -r repo part dir; do
        if [[ ! -f "$dir.tar.gz" ]]; then
            curl --fail --location --max-time 120 --retry 2 \
              "https://android.googlesource.com/platform/$repo/+archive/refs/heads/android13-release/$part.tar.gz" -o "$dir.tmp"
            mv "$dir.tmp" "$dir.tar.gz"
        fi
        mkdir -p "$dir"
        bsdtar -xf "$dir.tar.gz" -C "$dir"
    done < "$H/headers.txt"
    # Android 系統 libc++ 使用 __1，與 NDK 應用程式的 __ndk1 不同。
    sed 's/_LIBCPP_ABI_NAMESPACE __ndk1/_LIBCPP_ABI_NAMESPACE __1/' \
        "$NDK/sysroot/usr/include/c++/v1/__config_site" > config.h
    grep -q '_LIBCPP_ABI_NAMESPACE __1$' config.h
)
(
    cd "$W/info"
    for name in codec2_soft_common codec2_vndk codec2 utils stagefright_foundation c++; do
        debugfs -R "dump /system/lib64/lib$name.so lib$name.so" "$src/system.img"
        test -s "lib$name.so"
    done
    for name in EGL GLESv2; do
        debugfs -R "dump /lib64/egl/lib${name}_angle.so lib${name}_angle.so" "$src/vendor.img"
        test -s "lib${name}_angle.so"
    done
)
(
    cd "$W/aosp"
    aarch64-linux-android33-clang -O2 -fPIC -shared -Iaudio -Ihardware -Icutils -Isystem -Inativebase \
        -Inativewindow -Iarect "$H/audio.c" -ldl -llog -Wl,--no-undefined -o "$W/bin/audio.agentic.so"
    for typ in avc hevc; do
        hevc=0
        if [[ $typ == hevc ]]; then hevc=1; fi
        aarch64-linux-android33-clang++ -std=c++17 -O2 -fno-exceptions -fno-rtti -include config.h \
            -D__ANDROID_VNDK__ -Ic2 -Icomponents -Ivndk -Ibase -Ilog -Isystem -Icutils -Iutils \
            -Ifoundation -Inativebase -Ihardware -Inativewindow -Iarect -Ibinder -Wno-deprecated-declarations \
            '-D_LIBCPP_VERBOSE_ABORT(...)=__builtin_abort()' -fPIC -shared -nostdlib++ \
            -DHEVC="$hevc" -DORIGINAL="\"libaos_sw_$typ.so\"" "$H/codec.cpp" -L"$W/info" \
            -lcodec2_soft_common -lcodec2_vndk -lcodec2 -lutils -lstagefright_foundation -lc++ -ldl -llog \
            -Wl,--no-undefined,-z,nodelete,-soname,libcodec2_soft_${typ}dec.so -o "$W/bin/libaos_$typ.so"
    done
    aarch64-linux-android33-clang -O2 -fPIC -shared -Ihardware -Icutils -Isystem -Inativebase \
        -Inativewindow -Iarect "$H/gralloc.c" -o "$W/bin/gralloc.agentic.so" -ldl -llog -Wl,--no-undefined
)
python3 "$H/generate.py" "$W/include" "$W/obj"
aarch64-linux-android33-clang++ -std=c++17 -O2 -fPIC -shared -static-libstdc++ -fno-exceptions \
    -fno-rtti -I"$W/obj" "$H/guest.cpp" -L"$W/info" -Wl,--no-as-needed,-Bsymbolic,--no-undefined,-soname,libGLES_agentic.so \
    -lEGL_angle -lGLESv2_angle -llog -ldl -o "$W/bin/libGLES_agentic.so"
llvm-strip "$W/bin"/{libGLES_agentic,libaos_avc,libaos_hevc,gralloc.agentic}.so
xcrun clang -O2 -fobjc-arc -framework Foundation -framework AudioToolbox -framework AVFoundation \
    -framework CoreAudio "$H/audio.m" -o "$W/bin/aos-audio"
xcrun clang++ -std=c++17 -O2 -fobjc-arc -framework Foundation -framework CoreMedia \
    -framework CoreVideo -framework VideoToolbox "$H/video.mm" -o "$W/bin/aos-video"
fi
xcrun clang++ -std=c++17 -O2 -I"$W/include" -I"$W/obj" "$H/metal.cpp" -o "$W/bin/aos-gles"
printf '%s\n' "$angle" > "$W/bin/angle-dir"
install -m 755 "$H/launch.py" "$W/bin/aos-launch"
install -m 755 "$H/memory.py" "$W/bin/aos-memory"
