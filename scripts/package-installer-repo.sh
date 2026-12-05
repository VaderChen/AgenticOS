#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
case "$1" in ARM64) arch=aarch64;; X64) arch=x86_64;; *) exit 2;; esac
out=${AGENTICOS_INSTALL_SOURCE:-"$PWD/dist/InstallerSource"}
sign=${AGENTICOS_PACKAGE_KEYS:-"$PWD/build/host/installer/sign"}
trust="$PWD/build/host/installer/trust"
mkdir -p "$out/repository" "$trust"
[ -f "$sign/package.rsa" ] || { echo '請在獨立簽章目錄準備 package.rsa' >&2; exit 1; }
key=$(mktemp "$trust/.package.XXXXXX")
lock="$out/.publish-$arch"
mkdir "$lock" || { rm -f "$key"; exit 1; }
trap 'rm -f "$key"; rmdir "$lock"' EXIT
while read -r component version package_arch; do
    [ -z "$package_arch" ] || [ "$package_arch" = "$arch" ] || continue
    case "$component" in
        local-runtime) target=portable ;;
        local-runtime-avx2) target=avx2 ;;
        *) continue ;;
    esac
    case " ${2:-} " in "  "|*" $component "*) ;; *) continue;; esac
    runtime="dist/linux-$1/local-ai-${component#local-}"
    if [ ! -x "$runtime/llama-server" ] || [ ! -s "$runtime/LICENSE" ] ||
       ! grep -Fxq "${version%-r*}" "$runtime/version"; then
        ./scripts/build-local-ai-runtime.sh "$1" "$PWD/$runtime" "$target"
    fi
done < linux/installer/versions.tsv
openssl rsa -in "$sign/package.rsa" -pubout -out "$key"
chmod 644 "$key"
der=$(mktemp "$trust/.ota.XXXXXX")
openssl rsa -pubin -in "$key" -RSAPublicKey_out -outform DER -out "$der"
chmod 644 "$der"; mv "$der" "$trust/ota-public.der"
mv "$key" "$trust/package.rsa.pub"
./scripts/package-admin-tools.sh "$1"
docker run --rm -v "$PWD:/src:ro" -v "$out:/out" -v "$sign:/sign:ro" -v "$trust:/trust:ro" alpine:3.24.4 sh /src/linux/installer/packages "$1" "$arch" "${2:-}" "$(node scripts/release-version.cjs apk)"
