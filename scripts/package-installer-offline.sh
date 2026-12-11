#!/bin/sh
# 將基本系統、開機工具與常用無線韌體組成可離線驗章的套件庫。
set -eu
cd "$(dirname "$0")/.."
case "$1" in ARM64) cpu=aarch64; platform=arm64;; X64) cpu=x86_64; platform=amd64;; *) exit 2;; esac
out=${2:?}
keys=${AGENTICOS_PACKAGE_KEYS:-"$PWD/build/host/installer/sign"}
mkdir -p "$out/repository/$cpu"
out=$(CDPATH='' cd "$out" && pwd -P)
docker run --rm --platform "linux/$platform" -v "$out:/offline" -v "$keys:/sign:ro" \
    -v "$PWD/build/host/installer/trust/package.rsa.pub:/etc/apk/keys/package.rsa.pub:ro" \
    -v "$PWD/linux/installer/release-url:/release-url:ro" alpine:3.24.4 sh -ec '
    cpu=$1
    main=https://dl-cdn.alpinelinux.org/alpine/v3.24/main
    origin=$(cat /release-url)
    printf "%s\n%s\n" "$main" "${origin}stable/repository/$cpu/Packages.adb" > /tmp/repositories
    repo=/offline/repository/$cpu
    set -- alpine-base ca-certificates linux-lts grub-efi efibootmgr dosfstools e2fsprogs \
        blkid sfdisk openssh openssh-server-common-openrc agenticos-desktop agenticos-admin-tools
    apk --repositories-file /tmp/repositories update
    for name in intel iwlwifi ath10k ath11k ath12k realtek atheros mediatek brcm; do
        package=linux-firmware-$name
        if apk --repositories-file /tmp/repositories search --exact "$package" | grep -q .; then
            set -- "$@" "$package"
        fi
    done
    apk --repositories-file /tmp/repositories fetch --from repositories --recursive --output "$repo" "$@"
    cd "$repo"
    apk verify ./*.apk >/dev/null
    apk mkndx --sign-key /sign/package.rsa -o Packages.adb ./*.apk
    apk --no-network --repositories-file /dev/null --repository "$repo/Packages.adb" \
        fetch --simulate --recursive --from repositories "$@"
    apk verify Packages.adb
' sh "$cpu"
