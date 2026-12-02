#!/bin/sh
# 驗證選到的 QEMU 核心與 initramfs 是同一對，涵蓋 KVM 和一般 ARM64/X64。
set -eu
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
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
check() {
    actual=$(sh start)
    cpu=$(sh start --tcg-cpu "$HOST_ARCH")
    [ "$1" != kvm ] || cpu=host
    args="panic=1 quiet AGENTICOS_WEB_CPU=$cpu"
    [ "$2" != "$work/p10-tcg" ] || args="$args GALLIVM_PERF=nopt"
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
echo '平板、一般 ARM64、X64、KVM 與不完整的計時核心選擇均通過。'
