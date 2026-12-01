#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
arch=${1:?請指定 ARM64 或 X64}
case "$arch" in ARM64|X64) ;; *) exit 2;; esac
src="dist/linux-$arch"
stage=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-package.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/apps" "$stage/fonts" "$stage/licenses"
mkdir -p "$stage/graphics"
mkdir -p "$stage/sdk"
cp "$src"/graphics/vulkan-* "$stage/graphics/"
cp linux/webview/launch "$stage/graphics/webview-launch"
cp linux/sdk/* "$stage/sdk/"
cp "$src"/agenticos "$src"/agenticos-desktop "$src"/agenticos-monitor "$src"/agenticos-jail "$src"/agenticos-wifi-profile "$stage/"
cp "$src"/apps/*.aosapp "$stage/apps/"
cp assets/boot/agenticos.gif "$stage/agenticos-boot.gif"
cp "$src"/fonts/* "$stage/fonts/"
cp kernel/third_party/md4c/LICENSE.md "$stage/licenses/MD4C-LICENSE.md"
cp assets/NOTICE.txt assets/GPL-2.0.txt assets/OFL.txt assets/Apache-2.0.txt linux/third_party/STB-LICENSE "$stage/licenses/"
cp linux/install-desktop linux/install-toolchain linux/install-webview linux/agenticos-dev linux/60-agenticos.conf "$stage/"
cp linux/agenticos-wifi linux/agenticos-dhcp "$stage/"
if [ "$arch" = ARM64 ]; then
    mkdir -p "$stage/TB-X705F"
    cp linux/tablet-* linux/tablet.inittab "$stage/TB-X705F/"
    if [ -x "$src/graphics/tb-x705f-vulkan" ]; then
        cp "$src"/graphics/tb-x705f-* "$stage/TB-X705F/"
    fi
fi
test -f "dist/AgenticOS-Network-$arch.tar.gz" || ./scripts/package-linux-network.sh "$arch"
cp "dist/AgenticOS-Network-$arch.tar.gz" "$stage/"
cp linux/install-utilities "$stage/"
voice="dist/AgenticOS-Voice-$arch.tar.gz"
for input in scripts/package-linux-voice.sh scripts/package-linux-narrator.sh src/bin/voice-phones.rs linux/voice/play linux/voice/narrate.c linux/voice/Containerfile linux/voice/alsa.conf linux/voice/capture linux/voice/speak linux/voice/mandarin.awk linux/voice/decode src/bin/dictate.rs src/voice.rs; do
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
case "${2:-}" in
    '') ;;
    --development)
        cp "dist/AgenticOS-Toolchain-$arch.tar.gz" "$stage/"
        archive="dist/AgenticOS-Development-$arch.tar.gz" ;;
    *) echo '未知的套件選項' >&2; exit 2 ;;
esac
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
