#!/bin/bash
# 獨立的 Apple Silicon 測試環境，與正式版分開存放。
set -eu
umask 077
root=$(cd "$(dirname "$0")/.." && pwd -P)
base="$root/build/waydroid-apps"
app="$base/AgenticOS.app/Contents/MacOS/AgenticOS"
export AGENTICOS_WAYDROID_HOME="$base/runtime"
export AGENTICOS_WAYDROID_NETWORK="${AGENTICOS_WAYDROID_NETWORK:-1}"
export CFFIXED_USER_HOME="$base/user"
if [ "$(uname -m)" != arm64 ] || [ "$(uname -s)" != Darwin ]; then
    echo '此測試版需要 Apple Silicon Mac。' >&2
    exit 1
fi
if [[ -d "$base/runtime/compact" ]]; then
    boot=("$base"/runtime/compact/{Image,initrd.gz,root.qcow2,system.qcow2,vendor.qcow2})
else
    boot=("$base"/runtime/{root.qcow2,system.img,vendor.img,Image,online.gz,offline.gz})
fi
for file in "$app" "$base"/runtime/{qemu,qemu-img,agenticos,system-apps.img,data.img,font-list} "${boot[@]}"; do
    if [ ! -r "$file" ]; then
        echo "缺少測試檔案 $file，請參閱 docs/waydroid-mac.md。" >&2
        exit 1
    fi
done
mkdir -p "$CFFIXED_USER_HOME"
# 桌面固定 Full HD，Android 視窗的像素密度另由執行環境決定，不改動使用者偏好。
export AGENTICOS_WAYDROID_FHD="${AGENTICOS_WAYDROID_FHD:-1}"
if [[ -f "$base/runtime/frame-pci-v1" && -x "$base/runtime/aos-memory" ]]; then
    # 共用畫格通道減少搬移成本，預設以兩顆虛擬 CPU 執行，仍可為重負載指定核心數。
    export AGENTICOS_WAYDROID_CPUS="${AGENTICOS_WAYDROID_CPUS:-2}"
    export AGENTICOS_WAYDROID_MEMORY_MB="${AGENTICOS_WAYDROID_MEMORY_MB:-2048}"
fi
case ${1-} in
    --google-account) exec "$app" --google-account ;;
    '') exec "$app" --waydroid-desktop ;;
    --chooser) exec "$app" ;;
    *) echo '用法 ./Waydroid.command [--google-account | --chooser]' >&2; exit 2 ;;
esac
