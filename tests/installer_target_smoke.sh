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

# 安裝服務負責重啟。僅在安裝成功且開關開啟時執行，精靈可先結束。
sed -e 's|/usr/local/libexec/agenticos-setup-disk|setup_disk_fixture|' \
    -e 's|/var/log/agenticos-install.log|install.log|g' \
    "$repo/linux/installer/admin/disk-request" > "$fixture/disk-request"
mkdir "$fixture/restart"
test_restart() (
    cd "$fixture/restart"
    . "$fixture/disk-request"
    set_status() { printf '%s\n' "$1" > status; }
    candidates() { printf '%s\n' "$selection"; }
    setup_disk_fixture() { [ "$*" = "--check ${selection%% *}" ]; }
    sleep() { [ "$(cat status)" = done ] && [ "$1" = 10 ] && : > waited; }
    reboot() { [ -f waited ] && : > rebooted; }
    action=install
    selection="$expected"
    tools=no
    install_result=$2
    install_system() { return "$install_result"; }
    printf 'install\n%s\nno\n0\n\nzh-TW\n%s\n' "$selection" "$1" > processing
    set_status ready
    rm -f rebooted waited
    run_disk_request
)
test_restart yes 0
[ -f "$fixture/restart/rebooted" ]
[ "$(cat "$fixture/restart/status")" = done ]
test_restart no 0
[ ! -e "$fixture/restart/rebooted" ]
[ "$(cat "$fixture/restart/status")" = done ]
test_restart yes 1
[ ! -e "$fixture/restart/rebooted" ]
[ "$(cat "$fixture/restart/status")" = failed ]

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

# 自含基本套件庫可獨立使用。只含 AgenticOS 套件的媒體仍可搭配 Alpine 來源。
sed 's|alpine=/media/agenticos-packages/alpine/main|alpine=$FIXTURE_ALPINE|' \
    "$repo/linux/installer/source" > "$fixture/source"
export FIXTURE_ALPINE="$fixture/alpine/main"
cat > "$fixture/bin/apk" <<'APK'
#!/bin/sh
set -eu
case "$1" in
    --print-arch) echo x86_64 ;;
    --no-network)
        test "$*" = '--no-network --repositories-file /dev/null --repository /local/Packages.adb fetch --simulate --recursive --from repositories alpine-base linux-lts grub-efi agenticos-desktop'
        test -f "$FIXTURE_ALPINE/self-contained" ;;
    *) exit 2 ;;
esac
APK
chmod +x "$fixture/bin/apk"
mkdir -p "$FIXTURE_ALPINE/x86_64"
touch "$FIXTURE_ALPINE/self-contained"
base_repositories() {
    sh "$fixture/source" --base-repositories "$1" grub-efi agenticos-desktop
}
[ "$(base_repositories /local/Packages.adb)" = /local/Packages.adb ]
rm "$FIXTURE_ALPINE/self-contained"
touch "$FIXTURE_ALPINE/x86_64/Packages.adb"
[ "$(base_repositories /local/Packages.adb)" = "$(printf '/local/Packages.adb\n%s' "$FIXTURE_ALPINE")" ]
online=https://example.invalid/Packages.adb
mirror=https://dl-cdn.alpinelinux.org/alpine/v3.24/main
[ "$(base_repositories "$online")" = "$(printf '%s\n%s' "$online" "$mirror")" ]
rm "$FIXTURE_ALPINE/x86_64/Packages.adb"
[ "$(base_repositories /local/Packages.adb)" = "$(printf '/local/Packages.adb\n%s' "$mirror")" ]

# 已有預設路由時才補裝。開發工具暫時失敗時保留工作，已補齊的標準套件不重裝。
export FIXTURE_PENDING="$fixture/pending" FIXTURE_STATE="$fixture/state"
sed -e 's|pending=/etc/agenticos/deferred-packages|pending=$FIXTURE_PENDING|' \
    -e 's|/usr/local/sbin/agenticos-source|agenticos-source|' \
    "$repo/linux/installer/deferred-packages" > "$fixture/deferred-packages"
cat > "$fixture/bin/agenticos-source" <<'SOURCE'
#!/bin/sh
[ "$1" = --online-index ] || exit 2
echo https://example.invalid/Packages.adb
SOURCE
cat > "$fixture/bin/ip" <<'IP'
#!/bin/sh
[ ! -e "$FIXTURE_STATE/online" ] || echo 'default dev wlan0'
IP
cat > "$fixture/bin/apk" <<'APK'
#!/bin/sh
set -eu
test -e "$FIXTURE_STATE/online"
if [ "$1" = info ]; then
    test "$2" = --exists
    shift 2
    for package in "$@"; do [ -e "$FIXTURE_STATE/$package" ] || exit 1; done
    exit 0
fi
package=${10}
test "$1 $2 $3 $4 $5 $6 $7 $8 $9" = '--no-cache --timeout 15 --repository https://example.invalid/Packages.adb --wait 30 --cache-predownload add'
shift 9
case "$package" in
    libreoffice-writer) test "$*" = 'libreoffice-writer libreoffice-impress libreoffice-calc python3 poppler-utils' ;;
    *) test "$#" -eq 1 ;;
esac
echo "$package" >> "$FIXTURE_STATE/attempts"
if [ "$package" = agenticos-toolchain ] && [ ! -e "$FIXTURE_STATE/retry" ]; then exit 1; fi
for component in "$@"; do touch "$FIXTURE_STATE/$component"; done
APK
cat > "$fixture/bin/sleep" <<'SLEEP'
#!/bin/sh
set -eu
case "$1" in
    10) test ! -e "$FIXTURE_STATE/attempts"; touch "$FIXTURE_STATE/online" ;;
    60) test -e "$FIXTURE_PENDING"; test -e "$FIXTURE_STATE/agenticos-standard";
        test ! -e "$FIXTURE_STATE/retry"; touch "$FIXTURE_STATE/retry" ;;
    *) exit 2 ;;
esac
SLEEP
cat > "$fixture/bin/rc-update" <<'RC_UPDATE'
#!/bin/sh
test "$*" = 'del agenticos-deferred-packages default' && test ! -e "$FIXTURE_PENDING" &&
    touch "$FIXTURE_STATE/service-disabled"
RC_UPDATE
chmod +x "$fixture/bin/agenticos-source" "$fixture/bin/ip" "$fixture/bin/apk" "$fixture/bin/sleep" "$fixture/bin/rc-update"
printf 'yes\n' > "$FIXTURE_PENDING"
sh "$fixture/deferred-packages"
printf '%s\n' agenticos-standard agenticos-toolchain agenticos-toolchain libreoffice-writer > "$fixture/expected-attempts"
cmp "$fixture/expected-attempts" "$FIXTURE_STATE/attempts"
[ -e "$FIXTURE_STATE/agenticos-toolchain" ] && [ -e "$FIXTURE_STATE/libreoffice-impress" ] && [ -e "$FIXTURE_STATE/libreoffice-calc" ] && [ -e "$FIXTURE_STATE/service-disabled" ] && [ ! -e "$FIXTURE_PENDING" ]
rm "$FIXTURE_STATE/attempts" "$FIXTURE_STATE/agenticos-standard" "$FIXTURE_STATE/agenticos-toolchain"
printf 'no\n' > "$FIXTURE_PENDING"
sh "$fixture/deferred-packages"
[ "$(cat "$FIXTURE_STATE/attempts")" = agenticos-standard ] && [ ! -e "$FIXTURE_PENDING" ]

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
