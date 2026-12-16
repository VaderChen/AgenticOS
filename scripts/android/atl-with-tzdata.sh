#!/bin/sh
# 選裝於 /usr/local/bin/android-translation-layer，保留套件原有的 /usr/bin 執行器。
# 僅在帳號的 ART 資料目錄建立缺少的連結。保留現有時區檔與 ANDROID_ROOT。
set -eu
index=/usr/share/zoneinfo/tzdata
if [ -r "$index" ] && [ -n "${HOME:-}" ]; then
    data=${ANDROID_DATA:-${XDG_CACHE_HOME:-"$HOME/.cache"}/art}
    case "$data" in
        /*)
            dir="$data/misc/zoneinfo/current"
            if [ ! -e "$dir/tzdata" ] && [ ! -L "$dir/tzdata" ]; then
                (umask 077; mkdir -p "$dir" && ln -s "$index" "$dir/tzdata") ||
                    echo '無法建立 ART 時區連結' >&2
            fi
            if [ -r "$dir/tzdata" ]; then export ANDROID_DATA="$data"; fi
            ;;
    esac
fi
exec /usr/bin/android-translation-layer "$@"
