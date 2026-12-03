#!/bin/sh
# 建立同時適用於安裝精靈與 USB 救援的簽章套件庫。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in X64) cpu=x86_64; platform=amd64;; ARM64) cpu=aarch64; platform=arm64;; *) exit 2;; esac
keys=${AGENTICOS_PACKAGE_KEYS:-"$PWD/build/host/installer/sign"}
cache="$PWD/build/admin-tools/$1/apks"; mkdir -p "$cache" dist
stage=$(mktemp -d "$TMPDIR/admin-tools.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir "$stage/admin-tools"
while read -r name ver origin; do
    case "$name" in ''|'#'*) continue;; esac
    if [ "$origin" = local ]; then revision=$ver; continue; fi
    file="$name-$ver.apk"
    if [ ! -s "$cache/$file" ]; then
        curl -fsSL --retry 3 "https://dl-cdn.alpinelinux.org/alpine/v3.24/$origin/$cpu/$file" -o "$stage/$file"
        cp "$stage/$file" "$cache/$file"
    fi
    cp "$cache/$file" "$stage/admin-tools/"
done < linux/installer/admin/versions.tsv
docker run --rm --network none --platform "linux/$platform" -v "$stage:/out" -v "$keys:/sign:ro" \
    -v "$PWD/linux/installer/admin:/src:ro" -v "$PWD/build/host/installer/trust/package.rsa.pub:/etc/apk/keys/package.rsa.pub:ro" alpine:3.24.4 sh -ec '
    cd /out/admin-tools
    apk --keys-dir "/usr/share/apk/keys/$1" verify ./*.apk
    install -Dm755 /src/manage /tmp/root/usr/local/sbin/agenticos-admin
    install -Dm440 /src/sudoers /tmp/root/etc/sudoers.d/60-agenticos
    install -Dm600 /src/doas.conf /tmp/root/etc/doas.d/60-agenticos.conf
    export SOURCE_DATE_EPOCH=1796083200
    find /tmp/root -exec touch -d "@$SOURCE_DATE_EPOCH" {} +
    apk mkpkg --files /tmp/root --compression deflate:3 --sign-key /sign/package.rsa \
        --info name:agenticos-admin-tools --info "version:$2" --info arch:noarch \
        --info "description:AgenticOS system administration" --info license:LicenseRef-AgenticOS --info "depends:sudo doas" -o "agenticos-admin-tools-$2.apk"
    apk mkndx --sign-key /sign/package.rsa -o Packages.adb ./*.apk
    apk verify Packages.adb
    echo "$1" > architecture
    install -m755 /src/install .
    tar -czf /out/kit.tgz -C /out admin-tools' sh "$cpu" "$revision"
mv "$stage/kit.tgz" "dist/AgenticOS-AdminTools-$1.tar.gz"
