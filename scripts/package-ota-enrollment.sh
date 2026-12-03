#!/bin/sh
# 由已簽章的桌面 APK 製作首次更新媒體。根目錄權限供 Linux 更新程式檢查。
set -eu
cd "$(dirname "$0")/.."
case ${1:-} in ARM64) apkarch=aarch64 ;; X64) apkarch=x86_64 ;; *) echo '請指定 ARM64 或 X64' >&2; exit 2 ;; esac
source_dir=${AGENTICOS_INSTALL_SOURCE:-"$PWD/dist/InstallerSource"}
trust="$PWD/build/host/installer/trust"
version=$(node scripts/release-version.cjs apk)
archive="AgenticOS-OTA-enroll-$1.tar.gz"
docker run --rm --network none -v "$source_dir/repository/$apkarch:/repo:ro" \
    -v "$trust/package.rsa.pub:/trust/package.rsa.pub:ro" -v "$PWD/dist:/out" \
    alpine:3.24.4 sh -eu -c '
        work=$(mktemp -d); output=$(mktemp "/out/.$2.XXXXXX")
        trap '\''rm -rf "$work"; rm -f "$output"'\'' EXIT
        pkg="/repo/agenticos-desktop-$1.apk"; cd "$work"
        apk --keys-dir /trust verify "$pkg"
        mkdir unpack; (cd unpack && apk --keys-dir /trust extract "$pkg")
        cmp /trust/package.rsa.pub unpack/etc/apk/keys/package.rsa.pub
        mkdir -m 700 agenticos-enroll; cd agenticos-enroll
        cp ../unpack/opt/agenticos/agenticos ../unpack/opt/agenticos/agenticos-desktop .
        cp -R ../unpack/opt/agenticos/apps .
        cp ../unpack/etc/agenticos/ota-public.der .
        mkdir keys; cp /trust/package.rsa.pub keys/
        if [ "$3" = ARM64 ]; then cp ../unpack/opt/agenticos/board-update .; fi
        cd ..; tar -czf "$output" agenticos-enroll
        chmod 644 "$output"; mv "$output" "/out/$2"
    ' sh "$version" "$archive" "$1"
echo "dist/$archive"
