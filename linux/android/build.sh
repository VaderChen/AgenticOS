#!/bin/sh
# 產生 Wayland 協定繫結並編譯單視窗桌面介面。
set -eu
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
out=${1:?請指定輸出執行檔}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
shell=$(pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
wayland-scanner server-header "$shell" "$work/xdg-shell.h"
wayland-scanner private-code "$shell" "$work/xdg-shell.c"
${CC:-cc} -std=c11 -Os -Wall -Wextra -Werror -Wno-unused-parameter -I"$work" \
  "$src/display.c" "$work/xdg-shell.c" -o "$out" -s $(pkg-config --cflags --libs wayland-server xkbcommon)
