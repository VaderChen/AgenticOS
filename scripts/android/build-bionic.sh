#!/bin/sh
# 使用 Alpine bionic_translation 0_git20260927 原始碼，在暫存副本編譯。
set -eu
src=${1:?請指定原始碼目錄}
out=${2:?請指定輸出檔案}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp -R "$src" "$tmp/src"
file="$tmp/src/libc/libc-misc.c"
grep -q '^const struct prop_info \*bionic___system_property_find(' "$file"
grep -q '^// actually misc stuff' "$file"
{
    sed '/^const struct prop_info \*bionic___system_property_find(/,$d' "$file"
    cat "$(dirname "$0")/bionic-properties.c"
    sed -n '/^\/\/ actually misc stuff/,$p' "$file"
} >"$file.new"
mv "$file.new" "$file"
if [ "${AOS_BIONIC_MUSL:-0}" = 1 ]; then
    # 既有 Alpine 測試映像已含同版 pthread 與執行期依賴，只重建 libc。
    mkdir "$tmp/build"
    (
        cd "$tmp/src"
        cc -O2 -fPIC -D_GNU_SOURCE -fvisibility=hidden -c wrapper/wrapper.c -o ../wrapper.o
        cc -O2 -fPIC -D_GNU_SOURCE -DPAGESIZE=4096 -shared -Wl,-soname,libc_bio.so.0 \
            -Wl,--defsym,__fe_dfl_env=-1 -Wl,-wrap,_IO_file_xsputn \
            libc/*.c ../wrapper.o -Wl,--no-as-needed -l:libpthread_bio.so.0 \
            -l:libbsd.so.0 -l:libunwind.so.8 -lm -o ../build/libc_bio.so.0
    )
else
    meson setup --buildtype=release "$tmp/build" "$tmp/src"
    ninja -C "$tmp/build" libc_bio.so.0
fi
install -m755 "$tmp/build/libc_bio.so.0" "$out"
