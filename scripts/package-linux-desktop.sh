#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
arch=${1:?請指定 ARM64 或 X64}
case "$arch" in ARM64|X64) ;; *) exit 2;; esac
[ "$#" -eq 1 ] || { echo '僅提供標準套件，請使用獨立的開發工具鏈。' >&2; exit 2; }
src="dist/linux-$arch"
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-package.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/apps" "$stage/fonts" "$stage/licenses"
mkdir -p "$stage/graphics"
mkdir -p "$stage/sdk"
cp "$src"/graphics/vulkan-* "$stage/graphics/"
cp linux/webview/launch "$stage/graphics/webview-launch"
cp linux/browser/sandbox linux/browser/migrate-profile "$stage/"
cp -R linux/sdk/. "$stage/sdk/"
cp "$src"/agenticos "$src"/agenticos-desktop "$src"/agenticos-monitor "$src"/agenticos-jail "$src"/agenticos-wifi-profile "$stage/"
cp "$src/agenticos-bluetooth" "$stage/"
cp "$src/agenticos-chrome-downloads" "$stage/"
cp "$src/agenticos-spatial-hrtf.so" "$src/agenticos-spatial-output.so" "$stage/"
cp "$src"/apps/*.aosapp "$stage/apps/"
cp assets/boot/agenticos.gif "$stage/agenticos-boot.gif"
cp "$src"/fonts/* "$stage/fonts/"
cp kernel/third_party/md4c/LICENSE.md "$stage/licenses/MD4C-LICENSE.md"
cp assets/NOTICE.txt assets/GPL-2.0.txt assets/OFL.txt assets/Apache-2.0.txt assets/McBopomofo-MIT.txt assets/RustyDroid-MIT.txt assets/androidrecomp-MIT.txt assets/IronCalc-MIT.txt assets/IronCalc-THIRD-PARTY-NOTICES.md linux/third_party/STB-LICENSE linux/third_party/LUCIDE-LICENSE "$stage/licenses/"
cp linux/system/install-desktop linux/system/install-toolchain linux/system/install-webview linux/system/agenticos-dev linux/system/60-agenticos.conf "$stage/"
cp linux/system/xdg-open linux/system/agenticos-media linux/terminal/terminal-profile "$stage/"
cp linux/installer/bmc.openrc linux/installer/firewall.openrc "$stage/"
mkdir -p "$stage/matter"
cp linux/matter/agenticos-matter.openrc linux/matter/enable linux/matter/service.mjs linux/matter/package*.json "$stage/matter/"
cp linux/system/agenticos-wifi linux/system/agenticos-dhcp linux/system/agenticos-time linux/system/agenticos-kernel "$stage/"
if [ "$arch" = ARM64 ]; then
    mkdir -p "$stage/TB-X705F"
    cp linux/tablet/tablet-* linux/tablet/tablet.inittab "$stage/TB-X705F/"
    radio=dist/AgenticOS-Bluetooth-TB-X705F.tar.gz
    for input in "$src/agenticos-bluetooth" scripts/package-p10-bluetooth.sh linux/bluetooth/guest/*; do
        if [ ! -s "$radio" ] || [ "$input" -nt "$radio" ]; then
            ./scripts/package-p10-bluetooth.sh "$src/agenticos-bluetooth" "$radio"
            break
        fi
    done
    cp "$radio" linux/bluetooth/install-p10 "$src/agenticos-bluetooth-gateway" "$stage/TB-X705F/"
    sh linux/graphics/tb-x705f/payload stage "$src/graphics" "$stage/TB-X705F"
fi
network="dist/AgenticOS-Network-$arch.tar.gz"
if [ ! -s "$network" ] || [ linux/network/Containerfile -nt "$network" ] || [ linux/network/ext4-copy.c -nt "$network" ] || [ scripts/package-linux-network.sh -nt "$network" ]; then
    ./scripts/package-linux-network.sh "$arch"
fi
cp "dist/AgenticOS-Network-$arch.tar.gz" "$stage/"
cp linux/system/install-utilities linux/system/share-network-tools "$stage/"
cp linux/installer/update "$stage/agenticos-package-update"
cp linux/installer/source "$stage/agenticos-source"
cp linux/installer/release-url "$stage/"
cp build/host/installer/trust/package.rsa.pub "$stage/"
./scripts/package-admin-tools.sh "$arch"
tar -xzf "dist/AgenticOS-AdminTools-$arch.tar.gz" -C "$stage"
openssl rsa -pubin -in "$stage/package.rsa.pub" -RSAPublicKey_out -outform DER -out "$stage/ota-public.der"
if [ "$arch" = ARM64 ]; then cp dist/recovery-update-ARM64 "$stage/board-update"; fi
cp "$src/sparse-image" linux/system/compact-system-images "$stage/"
voice="dist/AgenticOS-Voice-$arch.tar.gz"
for input in scripts/package-linux-voice.sh scripts/package-linux-narrator.sh src/bin/voice-phones.rs linux/voice/play linux/voice/narrate.c linux/voice/Containerfile linux/voice/alsa.conf linux/voice/capture linux/voice/speak linux/voice/mandarin.awk linux/voice/decode src/bin/dictate.rs src/device/voice.rs; do
    if [ ! -f "$voice" ] || [ "$input" -nt "$voice" ]; then
        ./scripts/package-linux-voice.sh "$arch"
        break
    fi
done
cp "$voice" "$stage/"
cp linux/voice/install "$stage/install-voice"
cp linux/network/tool "$stage/network-tool"
cp linux/browser/launch "$stage/chrome-launch"
cp linux/browser/session "$stage/chrome-session"
cp linux/browser/install "$stage/install-chrome"
archive="dist/AgenticOS-Linux-$arch.tar.gz"
for component in WebView-VM WebKit Chrome; do
    cp "dist/AgenticOS-$component-$arch.tar.gz" "$stage/"
done
echo "$arch" > "$stage/architecture"
(
    cd "$stage"
    if command -v sha256sum >/dev/null 2>&1; then hasher=sha256sum; else hasher='shasum -a 256'; fi
    find . -type f ! -name SHA256SUMS -exec $hasher {} + | LC_ALL=C sort > SHA256SUMS
)
COPYFILE_DISABLE=1 tar -czf "$archive.new" -C "$stage" .
mv "$archive.new" "$archive"
printf '%s\n' "$archive"
