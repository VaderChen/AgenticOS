#!/bin/sh
set -eu

if [ "$#" -ne 4 ]; then
    echo '用法：refresh-installer-kernel.sh ARM64|X64 標準安裝ISO 核心套件目錄 新ISO' >&2
    exit 2
fi
case "$1" in
    ARM64) cpu=aarch64; platform=arm64; config=ARM64; extra=phy ;;
    X64) cpu=x86_64; platform=amd64; config=X86_64; extra=nfit ;;
    *) exit 2 ;;
esac
base=$(realpath "$2")
bundle=$(CDPATH='' cd "$(dirname "$3")" && pwd -P)/$(basename "$3")
output=$(CDPATH='' cd "$(dirname "$4")" && pwd -P)/$(basename "$4")
[ ! -e "$output" ] && [ ! -L "$output" ] || { echo '輸出 ISO 已存在。' >&2; exit 2; }

repo=$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d "$(dirname "$output")/.installer-kernel.XXXXXX")
prepared=''
key_container=''
cleanup() {
    if [ -n "$key_container" ]; then docker rm "$key_container" >/dev/null || :; fi
    if [ -n "$prepared" ]; then rm -r "$prepared"; fi
    rm -r "$work"
}
trap cleanup EXIT
bsdtar -tf "$base" > "$work/entries"
grep -q "^apks/$cpu/" "$work/entries" || { echo '安裝 ISO 與指定的架構不符。' >&2; exit 1; }
old_config=$(awk '/^boot\/config-[0-9][0-9.]*-[0-9]+-lts$/ {print; count++} END {exit count!=1}' "$work/entries") ||
    { echo '原 ISO 的核心版本不明確。' >&2; exit 1; }

boot_set=$bundle
if [ ! -d "$boot_set" ]; then
    alpine=$(bsdtar -xOf "$base" .alpine-release |
        awk '/^(alpine-standard-)?[0-9]+\.[0-9]+\.[0-9]+( [0-9]+)?$/ {
            sub(/^alpine-standard-/, "", $1); print $1; valid++
        } END {exit !(NR==1 && valid==1)}') || { echo '無法辨識 ISO 的 Alpine 穩定版號。' >&2; exit 1; }
    prepared=$(mktemp -d "$(dirname "$bundle")/.kernel-boot.XXXXXX")
    boot_set=$prepared
    image=alpine:$alpine
    set -- --platform "linux/$platform"
    if [ -n "${AGENTICOS_INSTALLER_APK_MIRROR:-}" ]; then
        mirror=$(realpath "$AGENTICOS_INSTALLER_APK_MIRROR")
        [ -s "$mirror/main/$cpu/APKINDEX.tar.gz" ] || { echo '找不到指定架構的 APK 套件索引。' >&2; exit 1; }
        key_container=$(docker create --platform "linux/$platform" "$image" true)
        mkdir "$work/keys"
        docker cp -L "$key_container:/etc/apk/keys/." "$work/keys/"
        docker rm "$key_container" >/dev/null
        key_container=''
        image=agenticos-local-boot-tools:$alpine
        docker build --build-arg "ALPINE_VERSION=$alpine" -t "$image" \
            -f "$repo/linux/installer/Boot.Containerfile" "$repo/linux/installer"
        set -- --network none -v "$mirror:/mirror:ro" -v "$work/keys:/target-keys:ro"
    fi
    docker run --rm "$@" --tmpfs /tmp:rw,exec -v "$boot_set:/out" "$image" sh -ec '
        arch=$1; extra=$2; workers=4
        if [ -d /target-keys ]; then
            printf "%s\n" /mirror/main > /tmp/kernel-repos
            if [ -s "/mirror/community/$arch/APKINDEX.tar.gz" ]; then echo /mirror/community >> /tmp/kernel-repos; fi
            set -- --keys-dir /target-keys --repositories-file /tmp/kernel-repos
            workers=$(nproc)
            [ "$workers" -le 6 ] || workers=6
        else
            apk add --no-cache alpine-conf openssl mkinitfs squashfs-tools kmod
            set -- --hostkeys
        fi
        umask 077
        export PACKAGER_PRIVKEY=/tmp/modloop.rsa PACKAGER_PUBKEY=/tmp/agenticos-modloop.rsa.pub
        export MKSQUASHFS_OPTS="-processors $workers"
        openssl genpkey -quiet -algorithm RSA -pkeyopt rsa_keygen_bits:3072 -out "$PACKAGER_PRIVKEY"
        openssl pkey -in "$PACKAGER_PRIVKEY" -pubout -out "$PACKAGER_PUBKEY"
        update-kernel --verbose --modloopsign --apk-pubkey "$PACKAGER_PUBKEY" --media --flavor lts --arch "$arch" "$@" \
            --package "xtables-addons-lts wireless-regdb" \
            --feature "ata base bootchart cdrom dhcp ext4 mmc nvme raid scsi squashfs usb virtio $extra" /out
        chmod -R a+rX /out/boot
    ' -- "$cpu" "$extra"
fi

set -- "$boot_set"/boot/config-*-lts
if [ "$#" != 1 ] || [ ! -s "$1" ] || ! grep -qx "CONFIG_$config=y" "$1"; then
    echo '核心套件的組態檔缺失、版本不明確或架構不符。' >&2
    exit 1
fi
release=${1##*/config-}
test -s "$boot_set/boot/vmlinuz-lts"
bsdtar -tf "$boot_set/boot/initramfs-lts" > "$work/initramfs"
awk -v prefix="lib/modules/$release/" '
    {sub(/^\.\//, ""); sub(/^usr\//, "")}
    index($0,prefix)==1 {found=1}
    END {exit !found}
' "$work/initramfs" || { echo 'initramfs 與核心模組的版本不符。' >&2; exit 1; }
signature=modloop-lts.SIGN.RSA.agenticos-modloop.rsa.pub
bsdtar -xOf "$boot_set/boot/initramfs-lts" "var/cache/misc/$signature" > "$work/modloop.sig"
bsdtar -xOf "$boot_set/boot/initramfs-lts" etc/apk/keys/agenticos-modloop.rsa.pub > "$work/modloop.pub"
openssl dgst -sha1 -verify "$work/modloop.pub" -signature "$work/modloop.sig" "$boot_set/boot/modloop-lts"

tools=agenticos-local-iso-tools
if ! docker image inspect "$tools" >/dev/null 2>&1; then
    docker build -t "$tools" -f "$repo/linux/installer/Containerfile" "$repo/linux/installer"
fi
docker run --rm --network none -v "$base:/base.iso:ro" -v "$boot_set:/core:ro" -v "$work:/work" "$tools" sh -ec '
    apk_version() {
        version=${1%-lts}
        printf "%s-r%s\n" "${version%-*}" "${version##*-}"
    }
    old=$1
    [ "$(apk version -t "$(apk_version "$2")" "$(apk_version "${old#boot/config-}")")" = ">" ] ||
        { echo "核心套件必須比 ISO 內的版本更新。" >&2; exit 1; }
    set -- -indev /base.iso -outdev /work/refreshed.iso -overwrite on -rm "/$old" --
    old_map=boot/System.map-${old#boot/config-}
    if grep -Fxq "$old_map" /work/entries; then
        set -- "$@" -rm "/$old_map" --
    fi
    if grep -Fxq boot/dtbs-lts /work/entries; then
        test -d /core/boot/dtbs-lts
        set -- "$@" -rm_r /boot/dtbs-lts --
    fi
    xorriso "$@" -map /core/boot /boot -boot_image any replay -commit
' -- "$old_config" "$release"
if [ -n "$prepared" ]; then
    mkdir "$bundle"
    if ! mv "$prepared/boot" "$bundle/boot"; then
        rmdir "$bundle"
        exit 1
    fi
fi
ln "$work/refreshed.iso" "$output"
printf '%s %s\n' "$release" "$output"
