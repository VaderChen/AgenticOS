#!/bin/sh
# 在建置主機產生獨立測試包。平板執行端只讀取現有的客體與 GPU 韌體。
set -eu
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
repo=$(CDPATH='' cd "$src/../.." && pwd)
cd "$repo"
. scripts/build-env.sh
out=${1:-"$repo/build/webview-virgl-smoke"}
mkdir -p "$out"
out=$(CDPATH='' cd "$out" && pwd)
work=$(mktemp -d "$out/work.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/early" "$work/engine" "$work/termux"
deb=virglrenderer-bin_1.3.0-3_aarch64.deb
digest=d181b1f318fa23fa7826b476a6a11ca7892f345643f4de1df9b66f1f55face5b
if [ ! -f "$out/$deb" ]; then
    curl --fail --silent --show-error --location "https://packages.termux.dev/apt/termux-main/pool/main/v/virglrenderer-bin/$deb" -o "$work/renderer.deb"
    printf '%s  %s\n' "$digest" "$work/renderer.deb" | shasum -a 256 -c -
    mv "$work/renderer.deb" "$out/$deb"
fi
printf '%s  %s\n' "$digest" "$out/$deb" | shasum -a 256 -c -
bsdtar -xf "$out/$deb" -C "$work/termux"
bsdtar -xf "$work/termux/data.tar.xz" -C "$work/termux"
bin="$work/termux/data/data/com.termux/files/usr/libexec/virglrenderer"
cp "$bin/virgl_test_server" "$work/virgl_test_server_android"
cp "$bin/libvirglrenderer.so" "$work/"
chmod 755 "$work/virgl_test_server_android"
chmod 644 "$work/libvirglrenderer.so"

for component in drop isolate relay strict; do
    case "$component" in
        drop) source_file=$src/drop.c; target=$work/drop;;
        isolate) source_file=$src/p10-renderer.c; target=$work/isolate;;
        relay) source_file=$src/relay.c; target=$work/early/relay;;
        strict) source_file=$repo/tests/webview_smoke.c; target=$work/strict;;
    esac
    zig cc -target aarch64-linux-musl -std=c11 -static -O2 -s -Wall -Wextra -Werror "$source_file" -o "$target"
done

cp linux/webview/protocol.h "$work/engine/"
{
    awk -F '[(),[:space:]]+' 'BEGIN {print ":root {"}
        /^AOS_COLOR/ {print "--aos-" $3 ": #" $4 ";"}
        /^AOS_METRIC/ {print "--aos-" $3 ": " $4 $5 ";"}
        END {print "}"}' linux/theme.def
    cat linux/webview/controls.css
} | od -An -v -tu1 | awk 'BEGIN {print "static const char system_style[] = {"}
    {for (i=1; i<=NF; i++) printf "%s,", $i; print ""}
    END {print "0};"}' > "$work/engine/style.h"
awk '/context = webkit_web_context_new\(\);/ {
    print
    print "  if (g_strcmp0(g_getenv(\"VTEST_SOCKET_NAME\"), \"/tmp/web/gpu\") == 0)"
    print "    webkit_web_context_add_path_to_sandbox(context, \"/tmp/web/gpu\", TRUE);"
    n++; next
} {print} END {if(n!=1) exit 1}' linux/webview/service.c > "$work/engine/service.c"
if [ -z "${WPE_BUILDER_IMAGE:-}" ]; then
    WPE_BUILDER_IMAGE=agenticos-virgl-wpe-builder:arm64
    docker build --platform linux/arm64 --target build -t "$WPE_BUILDER_IMAGE" -f linux/webview/Containerfile "$work/engine"
fi
docker run --rm --platform linux/arm64 -v "$work/engine:/src" -w /src "$WPE_BUILDER_IMAGE" sh -ec '
    cc -std=c11 -O2 -Wall -Wextra -Werror service.c -o webview $(pkg-config --cflags --libs wpe-webkit-2.0 wpe-platform-headless-2.0 epoxy)'
cp "$work/engine/webview" "$work/early/"
cp "$src/guest-init" "$work/early/"
cp "$src/start-qemu" "$work/qemu"
chmod 755 "$work/qemu" "$work/early/guest-init"
awk '/^for fs in / {
    print "$bb mount -t tmpfs tmpfs /newroot/mnt"
    print "$bb cp /webview /relay /guest-init /newroot/mnt/"
} /^exec .*switch_root/ {$0="exec $bb switch_root /newroot /mnt/guest-init"} {print}' linux/webview/vm/init > "$work/early/init"
chmod 755 "$work/early/init"
(cd "$work/early" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --no-xattrs --format=newc -cf - init guest-init webview relay) | gzip -1nc > "$work/extra.gz"
cp tests/webview_graphics/controls.html tests/webview_graphics/controls.js "$work/"
set -- strict controls.html controls.js qemu drop extra.gz isolate virgl_test_server_android libvirglrenderer.so
if [ -n "${CALCULATOR_PROBE:-}" ]; then cp "$CALCULATOR_PROBE" "$work/probe"; set -- "$@" probe; fi
(cd "$work" && COPYFILE_DISABLE=1 bsdtar -czf "$work/webview-virgl.tgz" "$@")
mv "$work/webview-virgl.tgz" "$out/webview-virgl.tgz"
shasum -a 256 "$out/webview-virgl.tgz"
