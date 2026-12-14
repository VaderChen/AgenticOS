#!/bin/sh
# 使用沙盒資料與替身工具，絕不存取主機的開機目錄。
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed 's/grub-script-check/check_menu/g; s/grub-editenv/edit_env/g; /^main() {/,$d' scripts/wifi-aspm-once.sh > "$work/functions"
cd "$work"
cat > test <<'EOF'
. ./functions
check_menu() {
    grep -q 'pcie_aspm.policy=performance' "$1" && grep -q 'initrd /boot/amd-ucode.img /boot/initramfs-lts' "$1"
}
edit_env() {
    case "$2" in
        list) cat grubenv ;;
        set) test ! -e fail && echo "$3" > grubenv ;;
        unset) : > grubenv ;;
        *) exit 1 ;;
    esac
}
case "$1" in
    restore) restore ;;
    *) prepare "$1" cmdline ;;
esac
EOF
cat > grub.cfg <<'EOF'
set default="0"
save_env next_entry
menuentry 'Alpine' {
  linux /boot/vmlinuz-lts root=UUID=test quiet
  initrd /boot/amd-ucode.img /boot/initramfs-lts
}
source $prefix/custom.cfg
EOF
echo 'menuentry "original" { echo existing; }' > original
cp original custom.cfg
: > grubenv
echo 'BOOT_IMAGE=/boot/vmlinuz-lts root=UUID=test quiet' > cmdline
reject() { if sh test "$1" 2>/dev/null; then exit 1; fi; }
sh test check
cmp original custom.cfg
test ! -s grubenv
echo 'next_entry=other' > grubenv
reject prepare
grep -qx 'next_entry=other' grubenv
: > grubenv
touch fail
reject prepare
cmp original custom.cfg
unlink fail
sh test prepare
grep -qx 'next_entry=agenticos-wifi-aspm-once' grubenv
grep -q 'root=UUID=test quiet pcie_aspm.policy=performance' custom.cfg
reject prepare
sh test restore
cmp original custom.cfg
test ! -s grubenv
sh test prepare
: > grubenv
cp custom.cfg generated
echo '# updated' >> custom.cfg
reject restore
grep -q updated custom.cfg
cp generated custom.cfg
sh test restore
cmp original custom.cfg
echo 'BOOT_IMAGE=/boot/vmlinuz-lts root=UUID=other quiet' > cmdline
reject prepare
cmp original custom.cfg
test ! -s grubenv
echo '單次開機準備、衝突、寫入失敗、取消、開機後還原及參數差異檢查通過'
