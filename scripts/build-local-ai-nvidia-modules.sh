#!/bin/sh
# 用已準備好的 x86_64 核心開發樹建置 NVIDIA 開放模組，供同版 GSP 與使用者空間驅動使用。
set -eu
if [ "$#" -ne 3 ]; then
    echo "用法  $0 核心建置目錄 NVIDIA原始碼封存 輸出目錄" >&2
    exit 2
fi
kernel=$(cd "$1" && pwd -P)
source=$2
output=$3
config=$kernel/include/config/auto.conf
release=$(cat "$kernel/include/config/kernel.release")
grep -qx 'CONFIG_X86_64=y' "$config"
test -s "$kernel/Module.symvers"
digest=9080b037628855914531017babc5e66d04ce77cf32383fd11ce20de7c53daecb
printf '%s  %s\n' "$digest" "$source" | sha256sum -c -
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar -xzf "$source" -C "$work" --strip-components=1

# 620.85.02 的 modeset 已使用核心的返回跳板，RM 的獨立編譯規則仍須帶入同一選項。
if grep -qx 'CONFIG_MITIGATION_RETHUNK=y' "$config"; then
    sed -i '/-mindirect-branch=thunk-extern)/a\
  CONDITIONAL_CFLAGS += -mfunction-return=thunk-extern
' "$work/src/nvidia/Makefile"
fi
if ! make -C "$work" -j"${JOBS:-$(nproc)}" modules SYSSRC="$kernel" SYSOUT="$kernel" > "$work/build.log" 2>&1; then
    tail -60 "$work/build.log" >&2
    exit 1
fi
if grep -E 'warning: objtool:|error: objtool:' "$work/build.log" >&2; then exit 1; fi
for name in nvidia nvidia-modeset nvidia-drm nvidia-uvm nvidia-peermem; do
    module=$work/kernel-open/$name.ko
    test "$(modinfo -F version "$module")" = 620.85.02
    magic=$(modinfo -F vermagic "$module")
    test "${magic%% *}" = "$release"
done
mkdir -p "$output"
install -m 0644 "$work"/kernel-open/*.ko "$output/"
printf '已為 %s 建置 NVIDIA 620.85.02 核心模組。\n' "$release"
