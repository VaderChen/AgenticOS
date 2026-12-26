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
zig cc -target "$triple-linux-musl" -std=c11 -DAGENTICOS_LINUX -static -Wl,--strip-debug -O2 -fno-builtin -Wall -Wextra -Werror -I"build/zlib-$arch" -iquote build linux/ui/font.c linux/ui/icons.c linux/ui/activity.c linux/shell/platform.c linux/display/display-info.c linux/monitor/gpu-clients.c linux/display/display-gpu.c linux/display/display-kms.c linux/display/display-color.c linux/display/display-motion.c linux/wallpaper/wallpaper.c linux/input/mouse-settings.c linux/input/touchpad.c linux/input/touchpad-settings.c linux/input/mouse-keys.c linux/input/key-repeat.c linux/input/keyboard-filters.c linux/input/sticky-keys.c linux/display/color-meter.c linux/display/magnifier.c linux/display/screenshot.c linux/monitor/hardware-status.c linux/connectivity/network-status.c linux/connectivity/network-lookup.c linux/connectivity/firewall-view.c linux/installer/view.c linux/installer/development.c linux/installer/package-task.c linux/installer/ota-view.c linux/installer/provider-view.c linux/audio/audio-control.c linux/audio/audio-devices-view.c linux/input/clipboard.c linux/agent/conversation-draft.c linux/input/clipboard-view.c linux/input/character-view.c linux/apps/calculator-view.c linux/input/ime.c linux/graphics/damage.c linux/graphics/orb-raster.c linux/graphics/client.c linux/webview/client.c linux/browser/client.c linux/browser/clipboard-wire.c linux/browser/image-clipboard.c linux/browser/tiles.c linux/agent/plan-view.c linux/agent/reply-question.c linux/monitor/monitor-view.c linux/monitor/process-view.c linux/monitor/hardware-view.c linux/apps/git-view.c linux/apps/svn-view.c linux/apps/print-view.c linux/connectivity/bluetooth-view.c linux/connectivity/wifi-query.c linux/connectivity/wifi-nearby.c linux/connectivity/wifi-saved.c linux/terminal/terminal.c linux/files/files-view.c linux/shell/desktop-open.c linux/agent/tool-log.c linux/agent/tool-catalog.c linux/shell/quick-launch.c linux/shell/notification-view.c linux/apps/vault-view.c linux/agent/memory-view.c linux/apps/app-view.c linux/apps/app-document.c linux/apps/app-review.c linux/apps/text-editor.c linux/apps/video-view.c linux/apps/media-view.c linux/sharing/vnc-share.c linux/sharing/screen-share.c linux/sharing/yourdesk-host.c linux/sharing/remote-viewer.c linux/android/android-icon.c linux/files/file-picker.c linux/shell/touch-ui.c linux/shell/power.c linux/shell/power-profile-view.c linux/shell/screen-idle.c linux/shell/startup-apps.c linux/clock/clock-timer.c linux/clock/clock-zone.c linux/clock/clock-alarm.c linux/clock/clock-world.c linux/shell/windows.c linux/shell/shell-menu.c linux/shell/desktop-design.c linux/shell/desktop-folder.c linux/ui/theme.c "build/assets-$arch.o" kernel/boot-splash.c kernel/voice-orb.c kernel/desktop.c kernel/richtext.c kernel/math-layout.c kernel/md-parser.c kernel/apps.c kernel/console.c kernel/runtime.c kernel/filesystem.c kernel/scheduler.c kernel/system.c kernel/drivers/serial.c "build/desktop-policy-$arch.o" "build/zlib-$arch/libz.a" -lm -o "dist/linux-$arch/agenticos-desktop"
node - "dist/linux-$arch/agenticos-desktop" <<'JS'
const fs = require('node:fs');
const desktop = fs.readFileSync(process.argv[2]);
const animation = fs.readFileSync('build/boot-art.bin');
if (!desktop.includes(animation)) {
    throw Error('桌面執行檔內的開機動畫與本次建置的資源不同');
}
JS
zig cc -target "$triple-linux-musl" -std=c11 -static -Wl,--strip-debug -O2 -Wall -Wextra -Werror linux/apps/app-jail.c -o "dist/linux-$arch/agenticos-jail"
zig cc -target "$triple-linux-musl" -std=c11 -static -Os -s -Wall -Wextra -Werror linux/system/sparse-image.c -o "dist/linux-$arch/sparse-image"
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
