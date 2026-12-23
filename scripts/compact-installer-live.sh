#!/bin/sh
# 在暫時的離線建置容器內執行，所有解開的檔案與一次性私鑰隨容器銷毀。
set -eu
set -o pipefail
case "$1" in aarch64) filter=arm;; x86_64) filter=x86;; *) exit 2;; esac
mkdir /tmp/live /tmp/packages /tmp/ram
cd /tmp/live
tar xzf /work/agenticos.apkovl.tar.gz
repo=/work/agenticos-offline/repository/$1
apk --no-network --keys-dir "$PWD/etc/apk/keys" extract --destination /tmp/packages \
    "$repo"/agenticos-desktop-*.apk "$repo"/agenticos-fonts-*.apk
manifest=etc/agenticos/live-assets.sha256
for path in opt/agenticos/agenticos opt/agenticos/agenticos-desktop usr/share/fonts/agenticos/*.ttf; do
    test -f "$path" && test ! -L "$path"
    cmp "$path" "/tmp/packages/$path"
    test "$(stat -c %a "$path")" = "$(stat -c %a "/tmp/packages/$path")"
    sha256sum "$path" >> "$manifest"
    rm "$path"
done
install -m755 /live-assets usr/local/libexec/agenticos-live-assets
printf '\nstart_pre() { /usr/local/libexec/agenticos-live-assets; }\n' >> etc/init.d/agenticos-installer
grep -q 'before agenticos;' etc/init.d/agenticos-installer
tar czf /work/live.tar.gz .
cd /tmp/ram
zcat /work/boot/initramfs-lts | cpio -idm
set -- var/cache/misc/modloop-lts.SIGN.RSA.*.pub
test "$#" = 1
openssl dgst -sha1 -verify "etc/apk/keys/${1#*.SIGN.RSA.}" -signature "$1" /work/boot/modloop-lts
rm "$1"
gzip -9c /work/boot/System.map-* > /work/symbols.gz
unsquashfs -no-progress -processors 4 -d /tmp/modules /work/boot/modloop-lts >/dev/null
(
    cd /tmp/modules
    # 僅省略安裝期間的 NVIDIA 大型 GSP 韌體，保留所有模組與其他顯示卡韌體。
    find modules/firmware/nvidia -type f -path '*/gsp/gsp-*.bin.zst' -size +9000k > /tmp/filter
    test -s /tmp/filter
    mksquashfs . /work/modloop -noappend -comp xz -Xbcj "$filter" -b 1M -processors 5 -no-progress -ef /tmp/filter
)
# 沿用 Alpine modloop 的驗章格式，簽章與驗證公鑰均放在開機 RAM 磁碟內。
key=agenticos-modloop.rsa.pub
sig=var/cache/misc/modloop-lts.SIGN.RSA.$key
openssl genpkey -quiet -algorithm RSA -pkeyopt rsa_keygen_bits:3072 -out /tmp/signing-key
openssl pkey -in /tmp/signing-key -pubout -out "etc/apk/keys/$key"
openssl dgst -sha1 -sign /tmp/signing-key -out "$sig" /work/modloop
openssl dgst -sha1 -verify "etc/apk/keys/$key" -signature "$sig" /work/modloop
find . -print0 | sort -z | cpio -o -0 -H newc | gzip -9 > /work/initramfs
