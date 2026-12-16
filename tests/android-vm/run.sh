#!/usr/bin/env bash
# 在 Apple Silicon 上用拋棄式快照驗證 ARM64 APK，所有連線介面停用。
set -euo pipefail
[[ $# == 4 ]] || { echo "用法 $0 ARM64開機目錄 測試磁碟.qcow2 套件名稱 新輸出目錄" >&2; exit 2; }
[[ -f "$2" && "$3" =~ ^[A-Za-z0-9_.]+$ ]]
here=$(cd "$(dirname "$0")" && pwd)
boot=$(cd "$1" && pwd)
mkdir -m 700 "$4"
out=$(cd "$4" && pwd)
python3 - "$boot/vmlinuz-lts" "$out/Image" <<'PY'
import pathlib, struct, sys, zlib
data = pathlib.Path(sys.argv[1]).read_bytes()
if data[4:8] == b"zimg" and data[24:28] == b"gzip":
    offset, size = struct.unpack_from("<II", data, 8)
    data = zlib.decompress(data[offset:offset+size], 31)
if data[56:60] != b"ARMd":
    sys.exit("請提供 ARM64 Image 或 gzip EFI zboot 核心")
pathlib.Path(sys.argv[2]).write_bytes(data)
PY
cp "$here/diag" "$here/guest" "$out/"
cp "$here/../android_apklayer_smoke.sh" "$out/probe.sh"
printf '%s\n' "$3" >"$out/package"
date +%s >"$out/epoch"
(
    cd "$out"
    chmod 755 diag
    chmod 644 package probe.sh
    gzip -dc "$boot/initramfs-lts"
    printf '%s\n' diag guest epoch package probe.sh | cpio -o -H newc
) | gzip -1 >"$out/initrd.gz"
qemu-system-aarch64 -accel hvf -machine virt,highmem=on -cpu host -m 6144 -smp 4 \
    -nodefaults -display none -serial stdio -monitor none -nic none -no-reboot \
    -kernel "$out/Image" -initrd "$out/initrd.gz" -append 'console=ttyAMA0 rdinit=/diag panic=2 loglevel=4' \
    -drive "if=none,id=root,file=${2//,/,,},format=qcow2,snapshot=on" -device virtio-blk-pci,drive=root \
    -drive "if=none,id=mods,file=${boot//,/,,}/modloop-lts,format=raw,readonly=on" -device virtio-blk-pci,drive=mods \
    -device virtio-rng-pci >"$out/console.log" 2>&1
python3 "$here/report.py" "$out"
tr -d '\r' <"$out/console.log" | grep -x 'APKLAYER_TEST_EXIT=0'
