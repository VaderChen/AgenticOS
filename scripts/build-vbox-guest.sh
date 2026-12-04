#!/bin/sh
# Alpine ARM64 的通用核心未啟用 vboxguest。只建置對應受支援 ABI 的模組。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
kernel=6.18.66
cache="$PWD/build/host/virtualbox-$kernel"
out="$PWD/dist/linux-ARM64/vbox"
mkdir -p "$cache" "$out"
if [ -s "$out/$kernel-0-virt/vboxguest.ko" ] &&
   [ -s "$out/$kernel-0-lts/vboxguest.ko" ] &&
   [ "$out/$kernel-0-virt/vboxguest.ko" -nt "$0" ] &&
   [ "$out/$kernel-0-lts/vboxguest.ko" -nt "$0" ]; then
    exit 0
fi
work=$(mktemp -d "$TMPDIR/vboxguest.XXXXXX")
trap 'rm -rf "$work"' EXIT
cat > "$work/SHA256SUMS" <<'SUMS'
0d93c53e935391e5aa1bf19e6292b8b7d2adf7879d6de7f55cb1afbd806179db  Makefile
6c9f559634988606c543c079c1b828f219273c1df434fd47c43fe0a9834073f5  vboxguest_core.c
e88ae72bf1a51159569777199d70016cd6967313d2bc0d085fec344f815e4c4f  vboxguest_core.h
da68fc26bc5eaf757ea544e98917de0c12e02117dcb6e0e768e354511503005a  vboxguest_linux.c
2ea1aea22832e316f1fcd7906a543339d7eea1d6ce064db7fe2cd14aff9cb9f6  vboxguest_utils.c
003f34d923ef4be0ba344b98105ca128ef4476fe902fdbec55ad347a52470036  vboxguest_version.h
632cec6e278ca36be50dc701f78d2249ea89917fb56469f685126c60ba67fbf1  vmmdev.h
SUMS
while read -r digest file; do
    if [ ! -s "$cache/$file" ] ||
       ! printf '%s  %s\n' "$digest" "$cache/$file" | shasum -a 256 -c --status; then
        curl -fsSL --retry 2 "https://raw.githubusercontent.com/gregkh/linux/v$kernel/drivers/virt/vboxguest/$file" -o "$work/$file"
        printf '%s  %s\n' "$digest" "$work/$file" | shasum -a 256 -c
        mv -f "$work/$file" "$cache/$file"
    fi
    cp "$cache/$file" "$work/$file"
done < "$work/SHA256SUMS"
docker run --rm --platform linux/arm64 -v "$work:/module" alpine:3.24.4 sh -ec '
    version=$1
    apk add --no-progress build-base "linux-virt-dev=$version-r0" "linux-lts-dev=$version-r0" elfutils-dev openssl-dev
    for flavor in virt lts; do
        release="$version-0-$flavor"
        src="/module/$release"
        mkdir "$src"
        cp /module/Makefile /module/*.[ch] "$src/"
        make -C "/usr/src/linux-headers-$release" M="$src" CONFIG_VBOXGUEST=m -j4 modules
        strip --strip-debug "$src/vboxguest.ko"
        strings "$src/vboxguest.ko" | grep -q "^vermagic=$release "
    done
' build-vbox-guest "$kernel"
for flavor in virt lts; do
    release="$kernel-0-$flavor"
    mkdir -p "$out/$release"
    install -m 644 "$work/$release/vboxguest.ko" "$out/$release/vboxguest.ko"
done
