#!/bin/sh
# 使用普通檔案模擬磁碟，讓驗收能在沒有 root 的主機執行。
set -eu
repo=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
inventory=${1:-$repo/linux/installer/admin/disks}
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
mkdir -p "$fixture/dev"
for name in disk-a disk-efi disk-busy disk-z; do
    sysdir="$fixture/sys/block/$name"
    mkdir -p "$sysdir/holders"
    printf '0\n' > "$sysdir/ro"
    printf '41943040\n' > "$sysdir/size"
    printf '25\n' > "$sysdir/diskseq"
    printf '259:3\n' > "$sysdir/dev"
    touch "$fixture/dev/$name"
done
printf 'GPT\n' > "$fixture/dev/disk-z"
for name in disk-efi disk-busy; do
    mkdir -p "$fixture/sys/block/$name/part/holders"
    printf '1\n' > "$fixture/sys/block/$name/part/partition"
    printf '%s\n' 259:4 > "$fixture/sys/block/$name/part/dev"
done
printf '23 21 259:4 / /mnt rw - vfat /dev/mock rw\n' > "$fixture/mountinfo"
printf '259:5\n' > "$fixture/sys/block/disk-efi/part/dev"
: > "$fixture/swaps"

# 保留正式候選清單及選擇邏輯，僅替換本測試用的裝置、sysfs 路徑和型別。
sed -e "s|/sys/block/|$fixture/sys/block/|g" \
    -e "s|/dev/|$fixture/dev/|g" \
    -e "s|/proc/self/mountinfo|$fixture/mountinfo|g" \
    -e "s|/proc/swaps|$fixture/swaps|g" \
    -e 's/\[ -b "\$dev" \]/[ -f "$dev" ]/' "$inventory" > "$fixture/candidates.sh"
candidates() ( blkid() { if [ -s "$1" ]; then echo 'PTTYPE="gpt"'; fi; }; . "$fixture/candidates.sh"; )

expected="$fixture/dev/disk-a  20 GiB  #25"
selection=$(candidates)
[ "$selection" = "$expected" ]
dev=${selection%% *}
candidates > "$fixture/fresh"
grep -Fxq "$selection" "$fixture/fresh"
[ "$dev" = "$fixture/dev/disk-a" ]
candidates inventory > "$fixture/inventory"
grep -Fxq "$(printf '%s  20 GiB  #25\tin-use' "$fixture/dev/disk-busy")" "$fixture/inventory"
grep -Fxq "$(printf '%s  20 GiB  #25\tpartitioned' "$fixture/dev/disk-efi")" "$fixture/inventory"
grep -Fxq "$(printf '%s  20 GiB  #25\thas-signature' "$fixture/dev/disk-z")" "$fixture/inventory"
candidates erasable > "$fixture/erasable"
! grep -Fq disk-busy "$fixture/erasable"
grep -Fxq "$fixture/dev/disk-z  20 GiB  #25" "$fixture/erasable"
[ "$(candidates alongside)" = "$fixture/dev/disk-efi  20 GiB  #25" ]

# 驗證安裝精靈送出的容量和傳給 Alpine 的參數。實際磁碟仍以普通檔案模擬。
mkdir "$fixture/state" "$fixture/bin"
sed -e "s|/run/agenticos-installer|$fixture/state|" \
    -e "s|/sys/block/|$fixture/sys/block/|g" \
    -e 's/\[ -b "\$disk" \]/[ -f "$disk" ]/' \
    "$repo/linux/installer/admin/setup-disk" > "$fixture/setup-disk.sh"
cat > "$fixture/bin/setup-disk" <<'SETUP_DISK'
#!/bin/sh
printf '%s\n' "${BOOT_SIZE:-}" "$@"
SETUP_DISK
chmod +x "$fixture/bin/setup-disk"
export PATH="$fixture/bin:$PATH"
unset BOOT_SIZE
printf 'install\n%s\nno\n' "$selection" > "$fixture/state/processing"
printf '\n-m\nsys\n%s\n' "$dev" > "$fixture/full"
sh "$fixture/setup-disk.sh" "$dev" -m sys > "$fixture/args"
cmp "$fixture/full" "$fixture/args"
printf '0\n' >> "$fixture/state/processing"
sh "$fixture/setup-disk.sh" "$dev" -m sys > "$fixture/args"
cmp "$fixture/full" "$fixture/args"
printf 'install\n%s\nno\n00016\n' "$selection" > "$fixture/state/processing"
sh "$fixture/setup-disk.sh" --check "$dev" > "$fixture/args"
[ ! -s "$fixture/args" ]
printf '300\n-R\n%s\n-m\nsys\n%s\n' "$((16000000000 / 1048576 - 302))" "$dev" > "$fixture/partial"
sh "$fixture/setup-disk.sh" "$dev" -m sys > "$fixture/args"
cmp "$fixture/partial" "$fixture/args"
for invalid in 12 22 1GB 1000000000; do
    printf 'install\n%s\nno\n%s\n' "$selection" "$invalid" > "$fixture/state/processing"
    if sh "$fixture/setup-disk.sh" "$dev" -m sys > "$fixture/args"; then exit 1; fi
    [ ! -s "$fixture/args" ]
done

menu="$repo/linux/installer/admin/dual-boot-menu"
root_uuid=250faff4-85b1-4b2b-822b-803941532929
efi_uuid=A012-B345
loader=/EFI/ubuntu/shimx64.efi
sh "$menu" "$root_uuid" "$efi_uuid" "$loader" Ubuntu > "$fixture/grub.cfg"
grep -Fxq 'set default=agenticos' "$fixture/grub.cfg"
grep -Fq "root=UUID=$root_uuid rootfstype=ext4" "$fixture/grub.cfg"
grep -Fxq "    search --no-floppy --fs-uuid --set=original '$efi_uuid'" "$fixture/grub.cfg"
grep -Fxq '    chainloader "($original)/EFI/ubuntu/shimx64.efi"' "$fixture/grub.cfg"
if sh "$menu" "$root_uuid" "$efi_uuid" /EFI/AgenticOS/grubx64.efi Ubuntu >/dev/null 2>&1; then exit 1; fi
if sh "$menu" "$(printf '%s\n%s' "$root_uuid" extra)" "$efi_uuid" "$loader" Ubuntu >/dev/null 2>&1; then exit 1; fi

# 兩種安裝模式共用的目標設定。只替換原 Live 系統的檔案來源。
mkdir -p "$fixture/live/etc/agenticos" "$fixture/live/etc/apk/keys" "$fixture/live/run/agenticos-installer"
for level in sysinit boot shutdown; do
    mkdir -p "$fixture/live/etc/runlevels/$level"
done
: > "$fixture/live/etc/apk/keys/package.rsa.pub"
printf 'ctrl_interface=/run/wpa_supplicant\nnetwork={\n  ssid="Test only"\n}\n' > "$fixture/live/etc/agenticos/wifi.conf"
sed -e 's| /etc/apk/keys/package.rsa.pub| "$FIXTURE_LIVE/etc/apk/keys/package.rsa.pub"|' \
    -e 's| /etc/agenticos/wifi.conf| "$FIXTURE_LIVE/etc/agenticos/wifi.conf"|' \
    -e 's| /run/agenticos-installer/edition| "$FIXTURE_LIVE/run/agenticos-installer/edition"|' \
    -e 's|"/etc/runlevels/\$level"|"$FIXTURE_LIVE/etc/runlevels/$level"|' \
    "$repo/linux/installer/admin/install-overlay" > "$fixture/install-overlay"
mkdir "$fixture/installed"
FIXTURE_LIVE="$fixture/live" sh "$fixture/install-overlay" "$fixture/no-live-config.tar.gz" \
    "$fixture/no-provider.json" https://example.invalid/alpine agenticos-standard
tar -tzf "$fixture/no-live-config.tar.gz" > "$fixture/entries"
if grep -q 'etc/agenticos/wifi\.conf$' "$fixture/entries"; then exit 1; fi
printf '%s\n' 'AgenticOS 測試精靈' > "$fixture/live/run/agenticos-installer/edition"
FIXTURE_LIVE="$fixture/live" sh "$fixture/install-overlay" "$fixture/overlay.tar.gz" \
    "$fixture/no-provider.json" https://example.invalid/alpine agenticos-standard
tar -xzf "$fixture/overlay.tar.gz" -C "$fixture/installed"
[ "$(readlink "$fixture/installed/etc/runlevels/default/agenticos-wifi")" = /etc/init.d/agenticos-wifi ]
cmp "$fixture/live/etc/agenticos/wifi.conf" "$fixture/installed/etc/agenticos/wifi.conf"
[ ! -x "$fixture/installed/etc/agenticos/wifi.conf" ]
tar -tvzf "$fixture/overlay.tar.gz" | grep -E '^\-rw-------.*etc/agenticos/wifi\.conf$' >/dev/null

# 沒有 Wi-Fi 裝置時，OpenRC 服務不啟動背景程序；有裝置則傳入同一個介面名稱。
(
    . "$repo/linux/installer/agenticos-wifi.openrc"
    wifi_fixture() {
        [ "$1" = --interface ]
        [ -n "$adapter" ] && printf '%s\n' "$adapter"
    }
    default_start() { action="start $command_args"; }
    mark_service_inactive() { action=inactive; }
    service_wasinactive() { [ "$action" = inactive ]; }
    default_stop() { action=stopped; }
    command=wifi_fixture
    adapter=
    start
    [ "$action" = inactive ]
    stop
    [ "$action" = inactive ]
    adapter=wlan-test
    start
    [ "$action" = 'start wlan-test' ]
    stop
    [ "$action" = stopped ]
)
