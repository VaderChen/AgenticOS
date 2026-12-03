#!/bin/sh
# 在獨立 QEMU ARM64 客體核對實際 ELF、唯讀掛載與網頁互動。
# 參數為 WebView 基底目錄及已由 loader/package 處理的 P10 initramfs。
set -eu
base=$(CDPATH='' cd "$1" && pwd)
image=$2
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
recipe=$root/linux/webview/vm/loader
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/early"
gzip -dc "$image" > "$work/content"
perl "$recipe/read-init.pl" "$work/original" "$work/installed" < "$work/content"
candidate=$(cut -d' ' -f1 "$recipe/candidate.sha256")
stock=$(awk '/ld-linux-/{print $1}' "$recipe/debian.sha256")
[ "$(cat "$work/installed")" = "$candidate" ]
awk '
    /^if .*AGENTICOS_WEBVIEW_PROFILE.*\/agenticos-web-loader\/activate/ {print "$bb sh /qa-before"; before++}
    /^for fs in dev proc sys; do / {print "$bb sh /qa-after"; after++}
    {print} END {if(before!=1 || after!=1) exit 1}' "$work/original" > "$work/early/init"
chmod +x "$work/early/init"
cat > "$work/early/qa-before" <<'BEFORE'
set -eu
bb=/bin/busybox
lib=/newroot/usr/lib/aarch64-linux-gnu
case "$QA_CASE" in
    new-version|other-architecture)
        version=2.43-7; arch=arm64
        if [ "$QA_CASE" = new-version ]; then version=2.43-8; else arch=amd64; fi
        printf 'Package: libc6\nStatus: install ok installed\nArchitecture: %s\nVersion: %s\n' "$arch" "$version" > /qa-status
        $bb mount -o bind /qa-status /newroot/var/lib/dpkg/status;;
    changed-loader|changed-libc)
        if [ "$QA_CASE" = changed-loader ]; then file=ld-linux-aarch64.so.1; else file=libc.so.6; fi
        $bb cp "$lib/$file" /qa-changed
        printf '!' >> /qa-changed
        $bb mount -o bind /qa-changed "$lib/$file";;
    missing) $bb rm /agenticos-web-loader/ld.so;;
    wrong-mode) $bb chmod 640 /agenticos-web-loader/ld.so;;
    wrong-elf) $bb cp /bin/busybox /agenticos-web-loader/ld.so;;
    mount-failure) $bb rm /agenticos-web-loader/staging;;
esac
$bb sha256sum "$lib/ld-linux-aarch64.so.1" > /qa-baseline
BEFORE
cat > "$work/early/qa-after" <<'AFTER'
set -eu
bb=/bin/busybox
file=/newroot/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1
before=$($bb cat /qa-baseline)
after=$($bb sha256sum "$file")
options=$($bb awk -v f="$file" '$5==f {print $6}' /proc/self/mountinfo)
echo "<6>loader-smoke $QA_CASE ${before%% *} ${after%% *} $options" > /dev/kmsg
AFTER
(cd "$work/early" && COPYFILE_DISABLE=1 bsdtar --uid 0 --gid 0 --no-xattrs --format=newc -cf "$work/probe.cpio" init qa-before qa-after)
gzip -1nc "$work/probe.cpio" > "$work/probe.gz"
cat "$image" "$work/probe.gz" > "$work/boot.img"
cc -O2 -std=c11 -Wall -Wextra -Werror "$root/tests/webview_smoke.c" -o "$work/smoke"
for condition in active no-profile new-version other-architecture changed-loader changed-libc wrong-elf missing wrong-mode mount-failure; do
    profile=AGENTICOS_WEBVIEW_PROFILE=p10-tcg
    [ "$condition" != no-profile ] || profile=''
    "$work/smoke" qemu-system-aarch64 -nodefaults -no-user-config -machine virt -accel tcg -cpu cortex-a55 \
        -smp 2 -m 768 -display none -monitor none -serial "file:$work/serial" -nic none -no-reboot \
        -kernel "$base/p10-tcg/kernel" -initrd "$work/boot.img" \
        -append "console=ttyAMA0 panic=1 AGENTICOS_WEB_CPU=cortex-a55 GALLIVM_PERF=nopt WPE_BUFFER_FORMAT=AR24:0:mapping QA_CASE=$condition $profile" \
        -drive "if=none,id=root,format=raw,readonly=on,file=$base/web.ext4" -device virtio-blk-device,drive=root \
        -device virtio-serial-device -chardev socket,id=page,fd=0 -device virtserialport,chardev=page,name=agenticos.web \
        -object rng-random,filename=/dev/urandom,id=rng -device virtio-rng-device,rng=rng
    tr -d '\r' < "$work/serial" | awk -v c="$condition" -v stock="$stock" -v candidate="$candidate" '
        /loader-smoke / {
            sub(/^.*loader-smoke /,"")
            if ($1!=c || ($1!="changed-loader" && $2!=stock)) exit 1
            if ($1=="active" ? ($3!=candidate || $4!~/^ro(,|$)/) : $3!=$2) exit 1
            print; ok++
        } END {if(ok!=1) exit 1}'
done
