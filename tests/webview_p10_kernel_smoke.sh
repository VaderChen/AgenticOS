#!/bin/sh
# 驗證選到的 QEMU 核心與 initramfs 是同一對，涵蓋 KVM 和一般 ARM64/X64。
set -eu
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
work=$(pwd -P)
mkdir -p bin host/lib p10-tcg
sed -e "s|/etc/tablet-board|$work/tablet-board|g" -e "s|/dev/kvm|$work/kvm|g" "$root/linux/webview/vm/start" > start
cat > bin/uname <<'SCRIPT'
#!/bin/sh
echo "$HOST_ARCH"
SCRIPT
cat > host/lib/ld-musl-aarch64.so.1 <<'SCRIPT'
#!/bin/sh
while [ "$#" -gt 1 ]; do
    case "$1" in -kernel|-initrd|-accel|-append) printf '%s\n' "$2";; esac
    shift
done
SCRIPT
ln -s ld-musl-aarch64.so.1 host/lib/ld-musl-x86_64.so.1
chmod 755 bin/uname host/lib/ld-musl-aarch64.so.1
export PATH="$work/bin:$PATH" HOST_ARCH=aarch64
p10_graphics='GALLIVM_PERF=nopt WPE_BUFFER_FORMAT=AR24:0:mapping'
check() {
    actual=$(sh start)
    cpu=$(sh start --tcg-cpu "$HOST_ARCH")
    [ "$1" != kvm ] || cpu=host
    args="panic=1 quiet AGENTICOS_WEB_CPU=$cpu"
    [ "$2" != "$work/p10-tcg" ] || args="$args $p10_graphics AGENTICOS_WEBVIEW_PROFILE=p10-tcg"
    expected=$(printf '%s\n' "$1" "$2/kernel" "$2/initramfs" "$args")
    [ "$actual" = "$expected" ]
}
touch p10-tcg/kernel p10-tcg/initramfs
check tcg "$work"
echo 'BOARD=其他機型' > tablet-board
check tcg "$work"
echo 'BOARD=TB-X705F' > tablet-board
check tcg "$work/p10-tcg"
touch kvm
check kvm "$work"
rm kvm
HOST_ARCH=x86_64 check tcg "$work"
rm p10-tcg/initramfs
check tcg "$work"
rm p10-tcg/kernel
check tcg "$work"
touch p10-tcg/initramfs
check tcg "$work"
echo '平板、一般 ARM64、X64、KVM 與不完整的計時核心選擇均通過。'

# 直接核對快取訓練和驗證啟動器的客體環境，維持與實際使用時相同的繪圖選項。
for arch in aarch64 x86_64; do
    ln -s "$work/host/lib/ld-musl-$arch.so.1" "bin/qemu-system-$arch"
    cpu=$(sh start --tcg-cpu "$arch")
    for mode in verify train; do
        base_args="panic=1 quiet"
        cache_args=''
        if [ "$mode" = verify ]; then base_args="$base_args AGENTICOS_WEB_CPU=$cpu"
        else cache_args=' MESA_SHADER_CACHE_DIR=/tmp/agenticos-mesa MESA_DISK_CACHE_SINGLE_FILE=1'; fi
        set -- "$root/linux/webview/vm/cache/launch" "$arch" "$cpu" /payload /initrd "$mode"
        [ "$(sh "$@" | tail -n 1)" = "$base_args$cache_args" ]
        if [ "$arch" = aarch64 ]; then
            profile_arg=''
            if [ "$mode" = verify ]; then profile_arg=' AGENTICOS_WEBVIEW_PROFILE=p10-tcg'; fi
            [ "$(sh "$@" nopt | tail -n 1)" = "$base_args $p10_graphics$profile_arg$cache_args" ]
        fi
    done
done
echo 'P10 與一般架構的著色器訓練和驗證參數均通過。'

# 模擬啟動器解析架構時發生 OTA 切版，舊版的核心與系統碟仍須從原目錄開啟。
mkdir -p releases/first releases/next
cp -R start host releases/first/
ln -s releases/first current
cat > bin/uname <<'SCRIPT'
#!/bin/sh
rm "$OTA_LINK"
ln -s releases/next "$OTA_LINK"
echo aarch64
SCRIPT
cat > releases/first/host/lib/ld-musl-aarch64.so.1 <<'SCRIPT'
#!/bin/sh
printf '%s\n' "$0" "$@"
SCRIPT
export OTA_LINK="$work/current"
sh current/start > arguments
test "$(readlink current)" = releases/next
grep -Fxq "$work/releases/first/host/lib/ld-musl-aarch64.so.1" arguments
grep -Fxq "$work/releases/first/kernel" arguments
grep -Fxq "$work/releases/first/initramfs" arguments
grep -Fxq "if=none,id=root,format=raw,readonly=on,file=$work/releases/first/web.ext4" arguments
echo '切版期間的啟動路徑與元件已核對。'
