#!/bin/sh
# 將單一架構的本機來源製作成資料光碟。Rock Ridge 保留索引檔名大小寫。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
case "${1:-}" in ARM64) cpu=aarch64;; X64) cpu=x86_64;; *) exit 2;; esac
source_dir=${AGENTICOS_INSTALL_SOURCE:-"$PWD/dist/InstallerSource"}
keys=${AGENTICOS_PACKAGE_KEYS:-"$PWD/build/host/installer/sign"}
trust="$PWD/build/host/installer/trust"
out=${2:-"$PWD/dist/AgenticOS-Packages-$1.iso"}
stage=$(mktemp -d "$TMPDIR/package-media.XXXXXX")
trap 'rm -rf "$stage"' EXIT
repo="$stage/disc/repository/$cpu"; mkdir -p "$repo"
build_version=$(node scripts/release-version.cjs apk)
while read -r name revision package_cpu; do
    case "$name" in ''|'#'*) continue;; esac
    [ -z "$package_cpu" ] || [ "$package_cpu" = "$cpu" ] || continue
    if [ "$revision" = @build ]; then revision=$build_version; fi
    file="agenticos-$name-$revision.apk"
    ln "$source_dir/repository/$cpu/$file" "$repo/$file" 2>/dev/null || cp "$source_dir/repository/$cpu/$file" "$repo/$file"
done < linux/installer/versions.tsv
while read -r name revision origin; do
    case "$name" in ''|'#'*) continue;; esac
    file="$name-$revision.apk"
    ln "$source_dir/repository/$cpu/$file" "$repo/$file" 2>/dev/null || cp "$source_dir/repository/$cpu/$file" "$repo/$file"
done < linux/installer/admin/versions.tsv
if ! docker image inspect agenticos-local-iso-tools >/dev/null 2>&1; then
    docker build -t agenticos-local-iso-tools -f linux/installer/Containerfile linux/installer
fi
docker run --rm -v "$stage:/work" -v "$keys:/keys:ro" -v "$trust:/trust:ro" agenticos-local-iso-tools sh -ec '
    cd "/work/disc/repository/$1"
    mkdir /tmp/trust; cp /usr/share/apk/keys/"$1"/*.pub /trust/package.rsa.pub /tmp/trust/
    apk --keys-dir /tmp/trust mkndx --sign-key /keys/package.rsa -o Packages.adb ./*.apk
    xorriso -as mkisofs -quiet -r -J -V AOSPACKAGES -o /work/source.iso /work/disc' sh "$cpu"
mv -f "$stage/source.iso" "$out"
