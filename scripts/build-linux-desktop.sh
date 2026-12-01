#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
arch=${1:-ARM64}
case "$arch" in ARM64) triple=aarch64;; X64) triple=x86_64;; *) echo "支援的架構為 ARM64 與 X64" >&2; exit 2;; esac
cargo run --quiet --release --locked --bin image-build -- --resources
mkdir -p "dist/linux-$arch/fonts" "dist/linux-$arch/apps"
cp apps/*.aosapp "dist/linux-$arch/apps/"
if command -v sha256sum >/dev/null 2>&1; then
    (cd assets/fonts/noto && sha256sum -c SHA256SUMS)
else
    (cd assets/fonts/noto && shasum -a 256 -c SHA256SUMS)
fi
for name in NotoSans NotoSansTC NotoSansJP NotoSansKR; do
    hb-subset --unicodes='*' --layout-features='*' --variations=wght=400 "assets/fonts/noto/$name.ttf" -o "dist/linux-$arch/fonts/$name-Regular.ttf"
done
cp assets/fonts/noto/*-OFL.txt "dist/linux-$arch/fonts/"
./scripts/build-graphics.sh "$arch"
zig cc -target "$triple-linux-musl" -std=c11 -DAGENTICOS_LINUX -static -O2 -fno-builtin -Wall -Wextra -Werror -iquote build linux/font.c linux/icons.c linux/platform.c linux/hardware-status.c linux/audio-control.c linux/graphics/damage.c linux/graphics/orb-raster.c linux/graphics/client.c linux/webview/client.c linux/browser/client.c linux/browser/tiles.c linux/plan-view.c linux/monitor-view.c linux/terminal.c linux/app-view.c linux/touch-ui.c linux/windows.c linux/shell-menu.c linux/assets.S kernel/boot-splash.c kernel/voice-orb.c kernel/desktop.c kernel/richtext.c kernel/math-layout.c kernel/md-parser.c kernel/apps.c kernel/console.c kernel/runtime.c kernel/filesystem.c kernel/scheduler.c kernel/system.c kernel/drivers/serial.c -lm -o "dist/linux-$arch/agenticos-desktop"
zig cc -target "$triple-linux-musl" -std=c11 -static -O2 -Wall -Wextra -Werror linux/app-jail.c -o "dist/linux-$arch/agenticos-jail"
cargo zigbuild --release --locked -p agenticos --bin agenticos --bin agenticos-monitor --bin agenticos-wifi-profile --target "$triple-unknown-linux-musl"
for file in agenticos agenticos-monitor agenticos-wifi-profile; do
    install -m 755 "${CARGO_TARGET_DIR:-target}/$triple-unknown-linux-musl/release/$file" "dist/linux-$arch/$file"
done
