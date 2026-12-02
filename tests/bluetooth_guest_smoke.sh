#!/bin/sh
# 驗證實際封裝的根檔案系統、加密演算法及 Linux 藍牙 HID 輸入路徑。
set -eu
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
archive=${1:-"$root/dist/AgenticOS-Bluetooth-TB-X705F.tar.gz"}
work=$(mktemp -d)
worker=
cleanup() {
    if [ -n "$worker" ]; then kill "$worker" 2>/dev/null || :; wait "$worker" 2>/dev/null || :; fi
    rm -rf "$work"
}
trap cleanup EXIT
tar -xzf "$archive" -C "$work"
cd "$work"
if command -v sha256sum >/dev/null; then sha256sum -c SHA256SUMS; else shasum -a 256 -c SHA256SUMS; fi
zig cc -target aarch64-linux-musl -std=c11 -static -Os -s -Wall -Wextra -Werror "$root/tests/bluetooth_guest_hid.c" -o probe
# 讓測試執行檔成為額外的唯讀 virtio 磁碟，不必在出貨系統加入除錯入口。
dd if=probe of=probe.disk bs=512 conv=sync 2>/dev/null
if [ -f system.img ]; then
    set -- -drive if=none,id=sys,format=raw,readonly=on,file=system.img -device virtio-blk-device,drive=sys \
        -device virtio-serial-device -chardev socket,id=reply,path=reply.sock,server=on,wait=off \
        -device virtserialport,chardev=reply,name=aos.test-output
    boot='root=PARTUUID=a65b7001-01 rootwait ro rootfstype=squashfs init=/bin/sh'
else
    set -- -initrd initramfs.gz
    boot='rdinit=/bin/sh'
fi
mkfifo commands
timeout 80 qemu-system-aarch64 -machine virt -accel tcg -cpu cortex-a55 -smp 1 -m 128 \
    -nodefaults -no-user-config -display none -nic none -monitor none -serial stdio -no-reboot \
    -object rng-random,filename=/dev/urandom,id=rng -device virtio-rng-device,rng=rng \
    -drive if=none,id=probe,format=raw,readonly=on,file=probe.disk -device virtio-blk-device,drive=probe,serial=AOSBT-QA \
    "$@" -kernel kernel -append "$boot panic=1 quiet console=ttyAMA0 -- -c \"echo AOS_TEST_READY; exec /bin/sh\"" \
    <commands >console 2>&1 &
worker=$!
exec 3>commands
while ! grep -q '^AOS_TEST_READY' console; do
    if ! kill -0 "$worker" 2>/dev/null; then cat console >&2; exit 1; fi
    sleep .1
done
cat >&3 <<'GUEST'
stty -echo
set -e
trap 'poweroff -f' EXIT
[ -c /dev/null ] || mount -t devtmpfs devtmpfs /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs tmpfs /run
if [ -d /modules ]; then for mod in /modules/*.ko; do insmod "$mod"; done; fi
test -x /usr/lib/bluetooth/bluetoothd
test -x /usr/bin/agenticos-bluetooth
test -c /dev/vhci
for alg in stdrng jitterentropy_rng ecdh-nist-p256; do awk -v name="$alg" '$1=="name" && $3==name {ok=1} END{exit !ok}' /proc/crypto; done
for d in /sys/block/vd*; do serial=; IFS= read -r serial <"$d/serial" || :; if [ "$serial" = AOSBT-QA ]; then cat "/dev/${d##*/}" >/run/check; fi; done
chmod 755 /run/check
/run/check || { cat /proc/bus/input/devices; dmesg | tail -16; exit 1; }
if [ ! -d /modules ]; then
    for port in /sys/class/virtio-ports/*; do
        IFS= read -r name <"$port/name" || :
        [ "$name" = aos.test-output ] || continue
        exec 4<>"/dev/${port##*/}"
        break
    done
    printf '\nAOS_PORT_%s\n' READY
    until IFS= read -r command <&4; do sleep .1; done
    [ "$command" = GO ]
    { printf '!'; dd if=/dev/zero bs=4096 count=512 2>/dev/null; } | /usr/bin/bt-port-output >&4
    exec 4>&-
fi
printf 'AGENTICOS_BT_%s\n' SMOKE_OK
exit
GUEST
if [ -f system.img ]; then
    while ! grep -q '^AOS_PORT_READY' console; do
        if ! kill -0 "$worker" 2>/dev/null; then cat console >&2; exit 1; fi
        sleep .1
    done
    # 故意在客體還有大量回覆時關窗，確認斷線後能跑完回收流程。
    if ! perl -MIO::Socket::UNIX -e '
        alarm 12;
        my $s = IO::Socket::UNIX->new(Peer => $ARGV[0]) or die $!;
        syswrite($s, "GO\n") == 3 or die $!;
        my $first;
        sysread($s, $first, 1) == 1 or die "收不到測試資料 $!\n";
        $first eq "!" or die "測試訊號不符\n";
        select undef, undef, undef, 0.1;
    ' reply.sock; then cat console >&2; exit 1; fi
fi
if ! wait "$worker" || ! grep -q 'AGENTICOS_BT_SMOKE_OK' console; then cat console >&2; exit 1; fi
worker=
exec 3>&-
echo '藍牙客體冷啟動、配對加密演算法及 HID 按鍵測試通過。'
