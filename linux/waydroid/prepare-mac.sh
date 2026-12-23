#!/bin/bash
# 以唯讀來源準備可選的 ARM64 執行環境，資料、核心與桌面 App 分開管理。
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
base="$root/tests/android-vm/waydroid"
case "${1-}" in
    --compact) [[ $# == 3 ]] || exit 2; dest=$3 ;;
    --refresh-window) [[ $# == 2 ]] || exit 2; dest=$2 ;;
    *) [[ $# == 4 ]] || { echo "用法 $0 --compact Waydroid-ARM64.iso 輸出目錄 或 $0 ARM64.iso Linux.qcow2 映像目錄 輸出目錄" >&2; exit 2; }; dest=$4 ;;
esac
mkdir -p "$dest"
out=$(cd "$dest" && pwd)
# 新版的顯示及音訊設定必須與現有執行目錄一致，避免混用不同世代的資料分區。
if [[ -n "${AGENTICOS_WAYDROID_HW:-}" && ( -d "$out/profiles" || -f "$out/data.img" ) ]]; then
    if [[ -x "$AGENTICOS_WAYDROID_HW/aos-audio-service" && ! -f "$out/aos-audio-service" ]] ||
       [[ -f "$out/aos-audio-service" && ! -x "$AGENTICOS_WAYDROID_HW/aos-audio-service" ]]; then
        echo 'Android 16 與舊版的執行環境需要不同的目錄。' >&2
        exit 1
    fi
fi
chmod 700 "$out"
temp=$(mktemp -d "$out/tmp.XXXXXX")
trap 'rm -rf "$temp"' EXIT
mkdir "$temp/apps"
dpi=${AGENTICOS_WAYDROID_DPI:-}
if [[ -z "$dpi" && -f "$out/window-dpi" ]]; then dpi=$(cat "$out/window-dpi"); fi
dpi=${dpi:-240}
case "$dpi" in
    160|192|480) printf '%s\n' "$dpi" >"$temp/apps/window-dpi" ;;
    240) ;;
    *) echo 'Android 視窗密度僅支援 160、192、240 或 480 dpi。' >&2; exit 2 ;;
esac
if [[ "$1" = --compact ]]; then
    # 只在初次建置時還原 system 以匯出原版字型，啟動時直接讀取壓縮映像。
    python3 "$root/scripts/android/pack-waydroid.py" extract "$2" "$out/compact"
    qemu-img convert -f qcow2 -O raw "$out/compact/system.qcow2" "$temp/system.img"
    python3 "$here/fonts.py" "$temp/system.img" "$out"
elif [[ "$1" = --refresh-window ]]; then
    for file in compact/initrd.gz data.img font-list Google.apk; do test -s "$out/$file"; done
else
    for path in "$1" "$2" "$3/system.img" "$3/vendor.img"; do test -s "$path"; done
    ln -sfn "$(cd "$(dirname "$2")" && pwd)/$(basename "$2")" "$out/root.qcow2"
    for img in system vendor; do ln -sfn "$(cd "$3" && pwd)/$img.img" "$out/$img.img"; done
    python3 "$here/fonts.py" "$out/system.img" "$out"
fi
if [[ "$1" != --refresh-window ]]; then
    if [[ "$1" == --compact && -n "${AGENTICOS_WAYDROID_HW:-}" &&
          -x "$AGENTICOS_WAYDROID_HW/aos-audio-service" &&
          -x "$AGENTICOS_WAYDROID_HW/qemu-system-aarch64" ]]; then
        engine="$(cd "$AGENTICOS_WAYDROID_HW" && pwd)/qemu-system-aarch64"
    else
        engine=$(command -v qemu-system-aarch64)
    fi
    ln -sfn "$engine" "$out/qemu"
    ln -sfn "$(command -v qemu-img)" "$out/qemu-img"
    # 只在全新稀疏檔案上延後日誌初始化。原有磁碟及其快照不可重新格式化。
    if [[ ! -e "$out/data.img" && ! -L "$out/data.img" ]]; then
        mke2fs -q -t ext4 -b 4096 -m0 -L data -E lazy_journal_init=1 "$temp/data.img" 1048576
        mv -n "$temp/data.img" "$out/data.img"
    fi
    "$here/build.sh" "$out"
else
    "$here/build.sh" "$out" --window-only
fi
cp "$out"/{window.jar,libaosframes.so,font-list} "$temp/apps/"
mke2fs -q -d "$temp/apps" -t ext4 -b 4096 -O ^has_journal -m0 -L apps "$temp/system-apps.img" 1024
mv "$temp/system-apps.img" "$out/system-apps.img"
printf '%s\n' "$dpi" >"$temp/window-dpi"
mv "$temp/window-dpi" "$out/window-dpi"
install -m 755 "$root/target/release/agenticos" "$out/agenticos"
if "$out/qemu" -device help >"$temp/devices" && grep -Fq '"aos-frame"' "$temp/devices"; then
    printf '1\n' >"$out/frame-pci-v1"
else
    rm -f "$out/frame-pci-v1"
fi
# 首次使用前從本機 Android 映像讀取商店圖示。啟動後改由 Android 提供自適應圖示。
if [[ "$1" != --refresh-window ]]; then
    image="$out/system.img"
    if [[ "$1" = --compact ]]; then image="$temp/system.img"; fi
    if (cd "$temp" && debugfs -R "dump /system/product/priv-app/Phonesky/Phonesky.apk store.apk" "$image" &&
        "$out/agenticos" --android-icon store.apk >store.rgba && [[ $(wc -c <store.rgba) -eq 36864 ]]); then
        mv "$temp/store.rgba" "$out/"
    fi
fi
if [[ "$1" = --compact || "$1" = --refresh-window ]]; then
    if [[ -n "${AGENTICOS_WAYDROID_HW:-}" ]]; then
        for f in aos-launch aos-video aos-audio aos-gles angle-dir; do test -s "$AGENTICOS_WAYDROID_HW/$f"; done
        install -m 755 "$AGENTICOS_WAYDROID_HW"/{aos-video,aos-audio,aos-gles} "$out/"
        if [[ -x "$AGENTICOS_WAYDROID_HW/aos-audio-service" ]]; then
            install -m 755 "$AGENTICOS_WAYDROID_HW/aos-audio-service" "$out/"
        fi
        install -m 600 "$AGENTICOS_WAYDROID_HW/angle-dir" "$out/"
        install -m 755 "$AGENTICOS_WAYDROID_HW/aos-launch" "$out/"
        if [[ -f "$AGENTICOS_WAYDROID_HW/aos-memory" ]]; then
            install -m 755 "$AGENTICOS_WAYDROID_HW/aos-memory" "$out/"
        fi
    fi
    exit 0
fi
bsdtar -xf "$1" -C "$out" boot/vmlinuz-lts boot/modloop-lts boot/initramfs-lts
cd "$out"
python3 - <<'PY'
import pathlib, struct, zlib
data = pathlib.Path('boot/vmlinuz-lts').read_bytes()
if data[4:8] == b"zimg" and data[24:28] == b"gzip":
    offset, size = struct.unpack_from("<II", data, 8)
    data = zlib.decompress(data[offset:offset+size], 31)
if data[56:60] != b"ARMd":
    raise SystemExit("請提供 ARM64 核心")
pathlib.Path("Image").write_bytes(data)
PY
cp font-list "$here/fonts" "$temp/"
cp "$base"/{diag,guest,prop} "$temp/"
chmod 755 "$temp/diag"
cp "$here/window-session" "$temp/packages-probe"
cp "$base/probe" "$temp/probe"
cd "$temp"
touch query window-mode
for mode in online offline; do
    echo "$mode" >netmode
    date +%s >epoch
    (gzip -dc "$out/boot/initramfs-lts"; printf '%s\n' diag guest epoch prop probe netmode query packages-probe window-mode fonts font-list | cpio -o -H newc) | gzip -1 >"$out/$mode.gz"
done
