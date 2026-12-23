#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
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
if [ "$arch" = ARM64 ]; then ./scripts/build-vbox-guest.sh; fi
sh ./scripts/build-linux-zlib.sh "$arch"
sh ./scripts/build-linux-spatial.sh "$arch"
zig cc -target "$triple-linux-musl" -std=c11 -O2 -Wall -Wextra -Werror -shared -fPIC \
    linux/voice/spatial-output.c -o "dist/linux-$arch/agenticos-spatial-output.so"
rustc --edition 2024 --crate-type lib --crate-name desktop_policy --emit=obj -C opt-level=2 -C panic=abort \
    --target "$triple-unknown-linux-musl" linux/desktop_policy/lib.rs -o "build/desktop-policy-$arch.o"
sh scripts/build-linux-assets.sh "$triple" "build/assets-$arch.o"
zig cc -target "$triple-linux-musl" -std=c11 -DAGENTICOS_LINUX -static -Wl,--strip-debug -O2 -fno-builtin -Wall -Wextra -Werror -I"build/zlib-$arch" -iquote build linux/font.c linux/icons.c linux/activity.c linux/platform.c linux/display-info.c linux/gpu-clients.c linux/display-gpu.c linux/display-kms.c linux/display-color.c linux/display-motion.c linux/wallpaper.c linux/mouse-settings.c linux/touchpad.c linux/touchpad-settings.c linux/mouse-keys.c linux/key-repeat.c linux/keyboard-filters.c linux/sticky-keys.c linux/color-meter.c linux/magnifier.c linux/screenshot.c linux/hardware-status.c linux/network-status.c linux/network-lookup.c linux/firewall-view.c linux/installer/view.c linux/installer/development.c linux/installer/package-task.c linux/installer/ota-view.c linux/installer/provider-view.c linux/audio-control.c linux/audio-devices-view.c linux/clipboard.c linux/conversation-draft.c linux/clipboard-view.c linux/character-view.c linux/calculator-view.c linux/ime.c linux/graphics/damage.c linux/graphics/orb-raster.c linux/graphics/client.c linux/webview/client.c linux/browser/client.c linux/browser/clipboard-wire.c linux/browser/image-clipboard.c linux/browser/tiles.c linux/plan-view.c linux/reply-question.c linux/monitor-view.c linux/process-view.c linux/hardware-view.c linux/git-view.c linux/svn-view.c linux/print-view.c linux/bluetooth-view.c linux/wifi-query.c linux/wifi-nearby.c linux/wifi-saved.c linux/terminal.c linux/files-view.c linux/desktop-open.c linux/tool-log.c linux/tool-catalog.c linux/quick-launch.c linux/notification-view.c linux/vault-view.c linux/memory-view.c linux/app-view.c linux/app-document.c linux/app-review.c linux/text-editor.c linux/video-view.c linux/media-view.c linux/vnc-share.c linux/screen-share.c linux/yourdesk-host.c linux/remote-viewer.c linux/android-icon.c linux/file-picker.c linux/touch-ui.c linux/power.c linux/power-profile-view.c linux/screen-idle.c linux/startup-apps.c linux/clock-timer.c linux/clock-zone.c linux/clock-alarm.c linux/clock-world.c linux/windows.c linux/shell-menu.c linux/desktop-design.c linux/desktop-folder.c linux/theme.c "build/assets-$arch.o" kernel/boot-splash.c kernel/voice-orb.c kernel/desktop.c kernel/richtext.c kernel/math-layout.c kernel/md-parser.c kernel/apps.c kernel/console.c kernel/runtime.c kernel/filesystem.c kernel/scheduler.c kernel/system.c kernel/drivers/serial.c "build/desktop-policy-$arch.o" "build/zlib-$arch/libz.a" -lm -o "dist/linux-$arch/agenticos-desktop"
node - "dist/linux-$arch/agenticos-desktop" <<'JS'
const fs = require('node:fs');
const desktop = fs.readFileSync(process.argv[2]);
const animation = fs.readFileSync('build/boot-art.bin');
if (!desktop.includes(animation)) {
    throw Error('桌面執行檔內的開機動畫與本次建置的資源不同');
}
JS
zig cc -target "$triple-linux-musl" -std=c11 -static -Wl,--strip-debug -O2 -Wall -Wextra -Werror linux/app-jail.c -o "dist/linux-$arch/agenticos-jail"
zig cc -target "$triple-linux-musl" -std=c11 -static -Os -s -Wall -Wextra -Werror linux/sparse-image.c -o "dist/linux-$arch/sparse-image"
zig cc -target "$triple-linux-musl" -std=c11 -static -Os -s -Wall -Wextra -Werror linux/browser/downloads.c -o "dist/linux-$arch/agenticos-chrome-downloads"
cargo zigbuild --release --locked -p agenticos --bin agenticos --bin agenticos-monitor --bin agenticos-wifi-profile --bin agenticos-bluetooth --target "$triple-unknown-linux-musl"
for file in agenticos agenticos-monitor agenticos-wifi-profile agenticos-bluetooth; do
    install -m 755 "${CARGO_TARGET_DIR:-target}/$triple-unknown-linux-musl/release/$file" "dist/linux-$arch/$file"
done
if [ "$arch" = ARM64 ]; then
    cargo zigbuild --release --locked -p agenticos --bin agenticos-bluetooth-gateway --target "$triple-unknown-linux-musl"
    install -m 755 "${CARGO_TARGET_DIR:-target}/$triple-unknown-linux-musl/release/agenticos-bluetooth-gateway" "dist/linux-$arch/"
fi
./scripts/build-linux-media.sh "$arch"
# 指定測試秒數後，先確認此次建置的播放器與音訊外掛可用。
if [ -n "${AGENTICOS_MEDIA_SMOKE_SECONDS:-}" ]; then
    case "$arch" in ARM64) platform=arm64;; X64) platform=amd64;; esac
    python3 tests/media_linux_matrix.py "dist/linux-$arch" --platform "$platform" \
        --seconds "$AGENTICOS_MEDIA_SMOKE_SECONDS"
fi
