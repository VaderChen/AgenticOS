#!/usr/bin/env bash
# 使用全新的資料分區，來源映像與既有 Linux 測試磁碟保持不變。
set -euo pipefail
compact=
graphics=(-nodefaults)
android16=false
minimum=2048
if [[ ${1:-} == --android16 ]];then
    android16=true
    minimum=1536
    graphics+=(-device virtio-gpu-pci,xres=540,yres=960)
    shift
    [[ ${1:-} == --compact && ( ${3:-} == --apps ||
        ( ${3:-} == --online && ${4:-} == --apps ) ) ]] || {
        echo 'Android 16 僅接受 --compact 映像 [--online] --apps 目錄 APK…' >&2
        exit 2
    }
fi
if [[ ${1:-} == --compact ]]; then
    [[ $# -ge 2 ]] || { echo "請指定 Waydroid 執行映像" >&2; exit 2; }
    compact=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
    shift 2
fi
nic=none
mode=offline
query=
report_flag=--sdk
if [[ ${1:-} == --online ]]; then
    shift
    mode=online
    report_flag=--online
    nic=user,model=virtio-net-pci,ipv6=off
    query="Taipei 101"
    if [[ ${1:-} == --query && $# -ge 2 ]]; then
        query=$2
        shift 2
        if [[ ! "$query" =~ ^[A-Za-z0-9][A-Za-z0-9\ ]{0,79}$ ]]; then
            echo "自動輸入限 1 至 80 個英文字母、數字和空格，首字不可空白" >&2
            exit 2
        fi
    fi
fi
batch=false
if [[ -n "$compact" ]]; then
    if [[ ${1:-} == --apps ]]; then
        shift
        set -- --apps "$compact" "$compact" "$compact" "$@"
    else
        set -- "$compact" "$compact" "$compact" "$@"
    fi
fi
if [[ ${1:-} == --apps && $# -ge 6 ]]; then
    shift
    batch=true
    output=$4
    inputs=("${@:5}")
elif [[ $# == 6 && ${1:-} != --apps ]]; then
    output=$6
    inputs=("$4" "$5")
else
    echo "用法 $0 [--online [--query 地點]] ARM64.iso Weston.qcow2 映像目錄 地圖.apk 測試.apk 新輸出目錄" >&2
    echo "或 $0 [--online] --apps ARM64.iso Weston.qcow2 映像目錄 新輸出目錄 APK或XAPK ..." >&2
    echo "精簡版使用 $0 --compact Waydroid-ARM64.iso [--online] --apps 新輸出目錄 套件.apk ..." >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
hardware=${AGENTICOS_WAYDROID_HW-"$here/../../../build/waydroid-apps/runtime"}
if [[ -n "$hardware" && $hardware != /* ]]; then hardware="$PWD/$hardware"; fi
engine=qemu-system-aarch64
if $android16 && [[ -n "$hardware" && -x "$hardware/qemu-system-aarch64" ]]; then
    engine="$hardware/qemu-system-aarch64"
fi
for tool in mke2fs debugfs bsdtar cpio "$engine" qemu-img python3; do
    command -v "$tool" >/dev/null || { echo "找不到 $tool" >&2; exit 1; }
done
sources=("$1" "$2" "$3/system.img" "$3/vendor.img")
if [[ -n "$compact" ]]; then sources=("$compact"); fi
for input in "${sources[@]}" "${inputs[@]}"; do
    [[ ( -f "$input" && -s "$input" ) || ( "$input" == "$compact" && -d "$input" ) ]] || { echo "缺少 $input" >&2; exit 1; }
done
mkdir -m 700 "$output"
out=$(cd "$output" && pwd)
work=$(mktemp -d "$out/tmp.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
link_input() {
    ln -s "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")" "$work/$2"
}
if [[ -n "$compact" ]]; then
    if [[ -d "$compact" ]]; then
        for f in Image initrd.gz root.qcow2 system.qcow2 vendor.qcow2; do link_input "$compact/$f" "$f"; done
    else
        python3 "$here/../../../scripts/android/pack-waydroid.py" extract "$compact" "$work"
    fi
else
    link_input "$1" boot.iso
    link_input "$2" root.qcow2
    link_input "$3/system.img" system.img
    link_input "$3/vendor.img" vendor.img
fi
if $batch; then
    python3 "$here/packages.py" "$work" "$out" "${inputs[@]}"
else
    link_input "$4" maps.apk
    link_input "$5" client.apk
fi
cd "$work"
if [[ -z "$compact" ]]; then
    bsdtar -xf boot.iso boot/vmlinuz-lts boot/modloop-lts boot/initramfs-lts
    cp "$here"/{diag,guest,probe,prop,packages-probe} .
    chmod 755 diag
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
fi
mke2fs -q -t ext4 -b 4096 -m0 -L data -E lazy_journal_init=1 data.img 1048576
limit=160
if $batch; then
    limit=$((100 + 55 * ${#inputs[@]}))
    if $android16; then
        limit=$((limit + 85))
        if [[ $mode == online ]]; then limit=$((limit + 90)); fi
    fi
    if ((limit > 600)); then limit=600; fi
else
    blocks=$(python3 -c 'import os; print(sum(os.stat(n).st_size for n in ("maps.apk","client.apk")) // 4096 + 20480)')
    mke2fs -q -t ext4 -b 4096 -O ^has_journal -m0 -L apps apps.img "$blocks"
    printf '%s\n' 'write maps.apk /maps.apk' 'write client.apk /client.apk' | debugfs -w -f - apps.img
    for apk in maps.apk client.apk; do
        debugfs -R "cat /$apk" apps.img | cmp "$apk" -
    done
fi
extra=()
format=raw
extension=img
if [[ -z "$compact" ]]; then
    date +%s >epoch
    echo "$mode" >netmode
    printf '%s\n' "$query" >query
    (gzip -dc boot/initramfs-lts; printf '%s\n' diag guest epoch prop probe netmode query packages-probe | cpio -o -H newc) | gzip -1 >initrd.gz
    second=(-drive if=none,id=mods,file=boot/modloop-lts,format=raw,readonly=on -device virtio-blk-pci,drive=mods)
    extra=(-drive if=none,id=maps,file=apps.img,format=raw,readonly=on -device virtio-blk-pci,drive=maps)
else
    format=qcow2
    extension=qcow2
    second=(-drive if=none,id=maps,file=apps.img,format=raw,readonly=on -device virtio-blk-pci,drive=maps)
    extra=(-device virtio-balloon-pci,free-page-reporting=on)
    printf '%s\n' "$query" >query
    (cat initrd.gz; printf 'query\n' | cpio -o -H newc | gzip -1) >test.gz
    mv test.gz initrd.gz
fi
launcher=("$engine")
if [[ -n "$compact" && -n "$hardware" && -x "$hardware/aos-launch" ]]; then
    launcher=("$hardware/aos-launch" "$engine")
    export AGENTICOS_HW_LOG="$out/hardware.log"
fi
if $android16 && [[ ! -x "$hardware/aos-audio-service" || ! -x "$hardware/aos-launch" || ! -x "$hardware/aos-gles" ]]; then
    echo '請用 AGENTICOS_WAYDROID_HW 指定 Android 16 的硬體服務目錄' >&2
    exit 2
fi
if $android16 && [[ "$mode" == online && -n "${AGENTICOS_TEST_QUALITY_READER:-}" ]]; then
    [[ "$AGENTICOS_TEST_QUALITY_READER" = /* && -x "$AGENTICOS_TEST_QUALITY_READER" ]] || exit 2
    launcher=(python3 "$here/hardware/quality.py" "$AGENTICOS_TEST_QUALITY_READER" "$out/quality.png" "${launcher[@]}")
fi
default_memory=2560
default_cpus=3
if [[ -n "$compact" ]]; then default_memory=2048; fi
# 連網時還需容納 Google 服務與串流緩衝區。保留環境變數供個別測量。
if $android16 && [[ "$mode" == offline ]]; then default_memory=1792; fi
if $android16 && [[ -x "$hardware/aos-memory" ]]; then
    default_cpus=2
    if [[ "$mode" == offline ]]; then default_memory=1664; else default_memory=1920; fi
fi
memory=${AGENTICOS_WAYDROID_MEMORY_MB:-$default_memory}
cpus=${AGENTICOS_WAYDROID_CPUS:-$default_cpus}
services=
if $android16 && [[ ${AGENTICOS_WAYDROID_SERVICES:-} == full ]]; then services=' aos.services=full'; fi
[[ "$cpus" =~ ^[1-8]$ ]] || exit 2
[[ "$memory" =~ ^[1-9][0-9]{3,4}$ && "$memory" -ge "$minimum" && "$memory" -le 16384 ]] || exit 2
echo "QEMU Memory MiB=$memory CPUs=$cpus"
python3 "$here/watch.py" --timeout "$limit" "${launcher[@]}" -accel hvf -machine virt,highmem=on -cpu host -m "$memory" -smp "$cpus" \
    "${graphics[@]}" -display none -serial stdio -monitor none -nic "$nic" -no-reboot \
    -kernel Image -initrd initrd.gz -append "console=ttyAMA0 rdinit=/diag panic=2 psi=1 loglevel=1 aos.net=$mode aos.epoch=$(date +%s)$services" \
    -drive if=none,id=root,file=root.qcow2,format=qcow2,snapshot=on -device virtio-blk-pci,drive=root \
    "${second[@]}" \
    -drive if=none,id=system,file=system."$extension",format="$format",readonly=on -device virtio-blk-pci,drive=system \
    -drive if=none,id=vendor,file=vendor."$extension",format="$format",readonly=on -device virtio-blk-pci,drive=vendor \
    -drive if=none,id=data,file=data.img,format=raw,snapshot=on -device virtio-blk-pci,drive=data \
    "${extra[@]}" \
    -device virtio-rng-pci >"$out/console.log" 2>&1
if $batch; then
    python3 "$here/packages_report.py" "$out"
else
    python3 "$here/../waydroid_report.py" "$out" "$report_flag"
fi
