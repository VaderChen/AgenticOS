#!/bin/sh
set -eu

if [ "$#" -ne 2 ]; then
    echo '用法：webview_native_root_smoke.sh <同架構的 WebKit 根目錄> <WebView 測試執行檔>' >&2
    exit 2
fi
if [ "$1" = --launch ]; then
    root=$2
    # 讓 WebKit 的內容沙箱能唯讀掛入它所需的 sysfs 目錄。
    exec bwrap --die-with-parent --new-session --clearenv \
        --unshare-user --unshare-pid --unshare-ipc --unshare-net --unshare-uts \
        --ro-bind "$root" / --proc /proc --dev /dev \
        --tmpfs /sys --tmpfs /tmp --tmpfs /run --tmpfs /dev/shm \
        --ro-bind /sys/block /sys/block --ro-bind /sys/bus /sys/bus \
        --ro-bind /sys/class /sys/class --ro-bind /sys/dev /sys/dev \
        --ro-bind /sys/devices /sys/devices \
        --perms 0700 --dir /tmp/webprofile \
        --setenv PATH /usr/local/bin:/usr/bin:/bin --setenv LC_ALL C.UTF-8 \
        --setenv HOME /tmp/webprofile --setenv XDG_RUNTIME_DIR /tmp/webprofile \
        --setenv GSETTINGS_BACKEND memory --setenv GST_REGISTRY_UPDATE no \
        --setenv GST_REGISTRY /usr/share/agenticos/gstreamer-registry.bin \
        -- /usr/local/bin/agenticos-webview
fi
root=$(CDPATH='' cd "$1" && pwd -P)
if [ ! -x "$root/usr/local/bin/agenticos-webview" ] || [ ! -x "$2" ]; then
    echo '請提供含 AgenticOS WebKit 的根目錄，以及已編譯的 WebView 測試。' >&2
    exit 1
fi
script=$(CDPATH='' cd "$(dirname "$0")" && pwd -P)/$(basename "$0")
exec "$2" /bin/sh "$script" --launch "$root"
