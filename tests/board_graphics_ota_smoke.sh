#!/bin/sh
# 僅在使用臨時金鑰、掛載測試 APK 的一次性 Alpine 容器內執行。
set -eu
mode=${1:?}; arch=${2:?}
case "$mode" in fresh|legacy|legacy-generic|other-arm|arm|x64) ;; *) exit 2;; esac
test -e /.dockerenv && test -r /fonts.apk && test -r /trust/package.rsa.pub
test "$arch" = "$(apk --print-arch)"
graphics=/opt/agenticos/graphics
stock=$graphics/boards/TB-X705F
package=/full/$arch/agenticos-desktop-2.0.0-r1.apk
valid() { apk --no-network --repositories-file /dev/null verify "$1"; }
add() { apk --no-network --repositories-file /dev/null add "$1"; }
legacy() {
    mkdir -p "$graphics"
    printf 'original worker' > "$graphics/tb-x705f-vulkan"
    printf 'original launcher' > "$graphics/board-vulkan"
    chmod 755 "$graphics/tb-x705f-vulkan" "$graphics/board-vulkan"
}
active() { sha256sum "$graphics/board-vulkan" "$graphics/tb-x705f-vulkan"; }

case "$mode" in
    fresh|legacy|legacy-generic|x64) echo BOARD=TB-X705F >/etc/tablet-board ;;
    other-arm) echo BOARD=OTHER >/etc/tablet-board ;;
    arm) test ! -e /etc/tablet-board ;;
esac
# 套件不可自行提供信任根以取得首次安裝授權。
mkdir /tmp/empty-keys
if apk --keys-dir /tmp/empty-keys verify "$package" >/tmp/untrusted 2>&1; then exit 1; fi
cp /trust/package.rsa.pub /etc/apk/keys/
valid "$package"
add /fonts.apk
if [ "$mode" = legacy ] || [ "$mode" = legacy-generic ]; then
    add "/generic/$arch/agenticos-desktop-2.0.0-r0.apk"
    legacy
    active >/tmp/original
fi
if [ "$mode" = legacy ]; then
    mkdir -p /run/agenticos-ota
    cp /meta.json /run/agenticos-ota/versions.json
    printf 'invalid' >/run/agenticos-ota/versions.json.sig
    if /opt/agenticos/agenticos --ota apply wrong >/tmp/rejected 2>&1; then exit 1; fi
    grep -q '版本索引簽章無效' /tmp/rejected
    cp /meta.sig /run/agenticos-ota/versions.json.sig
    if /opt/agenticos/agenticos --ota apply wrong >/tmp/rejected 2>&1; then exit 1; fi
    grep -q '請重新檢查並確認' /tmp/rejected
    active | cmp /tmp/original -
    echo '未受信任 APK、不正確索引簽章及未確認的更新均被拒絕；原工作程序完整。'
fi
if [ "$mode" = legacy-generic ]; then
    add "/generic/$arch/agenticos-desktop-2.0.0-r2.apk"
    active | cmp /tmp/original -
    test ! -e "$stock"
else
    add "$package"
    case "$mode" in
        fresh|legacy)
            test -x "$graphics/board-vulkan" && test -x "$graphics/tb-x705f-vulkan"
            test "$stock/tb-x705f-launch" -ef "$graphics/board-vulkan"
            test "$stock/tb-x705f-vulkan" -ef "$graphics/tb-x705f-vulkan"
            active >/tmp/enabled
            add "/generic/$arch/agenticos-desktop-2.0.0-r2.apk"
            test ! -e "$stock/tb-x705f-vulkan" && test ! -e "$stock/tb-x705f-launch"
            active | cmp /tmp/enabled -
            ;;
        arm|other-arm)
            test -x "$stock/tb-x705f-launch"
            test ! -e "$graphics/board-vulkan" && test ! -e "$graphics/tb-x705f-vulkan"
            ;;
        x64)
            test ! -e "$stock" && test ! -e "$graphics/board-vulkan" && test ! -e "$graphics/tb-x705f-vulkan"
            ;;
    esac
fi
test -x "$graphics/vulkan-gnu" && test -x "$graphics/vulkan-musl"
echo "通過 $mode ($arch)"

