#!/bin/sh
# 將板型、命名空間及套件目錄指向測試環境，記錄 Chrome 啟動器傳給 QEMU 的參數。
set -eu
root=$(CDPATH= cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/browser-kernel.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
work=$(pwd -P)
export HOME="$work/home" RESULT="$work/result" DATA="$work/data" HOST_ARCH=aarch64
export SANDBOX_TRACE="$work/sandbox-trace"
REAL_AWK=$(command -v awk)
export REAL_AWK
browser=$DATA/browser-releases/first
runtime=$DATA/webview-releases/first
p10=$runtime/p10-tcg
mkdir -p bin "$HOME" ns "$browser" "$runtime/host/lib" "$p10"
ln -s "$browser" "$DATA/browser"
ln -s "$runtime" "$DATA/webview-vm"
printf '磁碟' > "$HOME/profile.ext4"
printf 'BOARD=TB-X705F\n' > board
sed -e "s|/var/lib/agenticos-dev|$DATA|g" -e "s|/proc/self/ns|$work/ns|g" \
    -e "s|/etc/tablet-board|$work/board|g" -e "s|/dev/kvm|$work/kvm|g" \
    -e "s|/etc/resolv.conf|$work/resolv.conf|g" \
    -e "s|/usr/local/libexec/agenticos-browser-sandbox|$work/sandbox|g" \
    -e "s|/usr/local/libexec/agenticos-browser-migrate-profile|$work/migrate|g" \
    -e "s|/usr/local/libexec/agenticos-chrome-session|$work/native|g" "$root/linux/browser/launch" > launch
cat > bin/uname <<'SH'
#!/bin/sh
echo "$HOST_ARCH"
SH
cat > "$runtime/host/lib/ld-musl-aarch64.so.1" <<'SH'
#!/bin/sh
printf '%s\n' "$0" "$@" > "$RESULT"
SH
chmod +x bin/uname "$runtime/host/lib/ld-musl-aarch64.so.1"
ln -s ld-musl-aarch64.so.1 "$runtime/host/lib/ld-musl-x86_64.so.1"
export PATH="$work/bin:$PATH"
arg() { "$REAL_AWK" -v key="$1" '$0 == key { getline; print; exit }' "$RESULT"; }
check() {
    sh launch
    for flag in kernel initrd accel cpu smp; do
        value=$(arg "-$flag")
        if [ "$value" != "$1" ]; then
            printf '%s 預期 %s，收到 %s\n' "$flag" "$1" "$value" >&2
            exit 1
        fi
        shift
    done
    grep -Fqx "$runtime/host/usr/bin/qemu-system-$HOST_ARCH" "$RESULT"
    grep -Fqx "if=none,id=os,format=raw,readonly=on,file=$browser/chrome.ext4" "$RESULT"
    grep -Fqx "if=none,id=profile,format=raw,discard=unmap,file=$HOME/profile.ext4" "$RESULT"
}
legacy() { check "$browser/kernel" "$browser/initramfs" tcg,thread=single cortex-a55 1; }
shared() { check "$p10/kernel" "$p10/chrome-initramfs" tcg,thread=single cortex-a55 1; }
digest=$(printf '%064d' 1)
printf '%s  kernel\n' "$digest" > "$browser/SHA256SUMS"
printf '%s  ./kernel\n' "$digest" > "$runtime/SHA256SUMS"
legacy
printf '網路' > "$p10/chrome-initramfs"
legacy
printf '核心' > "$p10/kernel"
: > "$p10/chrome-initramfs"
legacy
rm "$p10/chrome-initramfs"
printf 'WebView' > "$p10/initramfs"
legacy
printf '網路' > "$p10/chrome-initramfs"
shared
printf '%s  ./kernel\n' "$digest" > "$browser/SHA256SUMS"
shared
rm "$browser/SHA256SUMS"
legacy
printf '%064d  kernel\n' 2 > "$browser/SHA256SUMS"
legacy
printf 'x  kernel\n' > "$runtime/SHA256SUMS"
cp "$runtime/SHA256SUMS" "$browser/SHA256SUMS"
legacy
printf '%s  kernel\n' "$digest" > "$browser/SHA256SUMS"
printf '%s  ./kernel\n' "$digest" "$digest" > "$runtime/SHA256SUMS"
legacy
printf '%s  ./kernel\n' "$digest" > "$runtime/SHA256SUMS"
touch kvm
check "$browser/kernel" "$browser/initramfs" kvm host 2
rm kvm
(export HOST_ARCH=x86_64; check "$browser/kernel" "$browser/initramfs" tcg,thread=single max 2)
printf 'BOARD=other\n' > board
check "$browser/kernel" "$browser/initramfs" tcg,thread=single max 2
printf 'BOARD=TB-X705F\n' > board
touch ns/pid
check "$browser/kernel" "$browser/initramfs" tcg max 2
rm ns/pid

# 只有本次工作階段備妥通道，而且客體宣告支援時，才接上下載傳輸。
download_channel() { AGENTICOS_CHROME_DOWNLOAD_FD=6 sh launch 6<> "$work/downloads"; }
download_channel
if grep -Fqx socket,id=downloads,fd=6 "$RESULT"; then exit 1; fi
printf '%s\n' aosd1 > "$browser/download-export-v1"
sh launch
if grep -Fqx socket,id=downloads,fd=6 "$RESULT"; then exit 1; fi
download_channel
grep -Fqx socket,id=downloads,fd=6 "$RESULT"
grep -Fqx 'virtserialport,chardev=downloads,name=agenticos.browser.downloads' "$RESULT"

# 支援圖片的桌面與客體都備妥時，才建立獨立通道。
image_channel() { AGENTICOS_CHROME_IMAGE_FD=7 sh launch 7<> "$work/clipboard"; }
image_channel
if grep -Fqx socket,id=clipimage,fd=7 "$RESULT"; then exit 1; fi
printf '%s\n' aosi1 > "$browser/clipboard-image-v1"
sh launch
if grep -Fqx socket,id=clipimage,fd=7 "$RESULT"; then exit 1; fi
image_channel
grep -Fqx socket,id=clipimage,fd=7 "$RESULT"
grep -Fqx 'virtserialport,chardev=clipimage,name=agenticos.browser.clipboard' "$RESULT"

# 能以原生啟動的主機會先移轉，沙箱未建立時改由客體讀取同一份資料。
cat > sandbox <<'SH'
#!/bin/sh
if [ "$1" = --probe ]; then
    printf '%s\n' probe >> "$SANDBOX_TRACE"
    exit "${SANDBOX_PROBE_RESULT:-0}"
fi
printf '%s\n' image >> "$SANDBOX_TRACE"
printf 'native-image %s\n' "$4" > "$RESULT"
exit "${SANDBOX_RESULT:-125}"
SH
cat > migrate <<'SH'
#!/bin/sh
mkdir "$2"
cp "$1" "$2/migrated"
SH
printf '#!/bin/sh\nexit "${LOCK_RESULT:-0}"\n' > bin/flock
chmod +x sandbox migrate bin/flock
printf '%s\n' 9p2000.L > "$browser/profile-9p"
SANDBOX_PROBE_RESULT=125 sh launch
printf '%s\n' probe | cmp - "$SANDBOX_TRACE"
grep -Fqx "if=none,id=profile,format=raw,discard=unmap,file=$HOME/profile.ext4" "$RESULT"
test "$(arg -initrd)" = "$p10/chrome-initramfs"
test ! -e "$HOME/browser-profile"
: > "$SANDBOX_TRACE"
sh launch
printf '%s\n' probe image | cmp - "$SANDBOX_TRACE"
cmp "$HOME/profile.ext4" "$HOME/browser-profile/migrated"
grep -Fqx "local,id=profile,path=$HOME/browser-profile,security_model=none,writeout=immediate" "$RESULT"
grep -Fqx 'virtio-9p-device,fsdev=profile,mount_tag=aos-chrome-profile' "$RESULT"
grep -Fq 'agenticos.profile=shared' "$RESULT"
test "$(arg -initrd)" = "$browser/initramfs"
chrome_dir="$HOME/browser-profile/.config/agenticos-chrome"
mkdir -p "$chrome_dir"
ln -s old-guest-104 "$chrome_dir/SingletonLock"
ln -s /tmp/old-guest/SingletonSocket "$chrome_dir/SingletonSocket"
printf '%s\n' keep > "$chrome_dir/SingletonCookie"
if LOCK_RESULT=1 sh launch 2>/dev/null; then exit 1; fi
test -L "$chrome_dir/SingletonLock"
: > "$SANDBOX_TRACE"
SANDBOX_PROBE_RESULT=125 SANDBOX_RESULT=0 sh launch
printf '%s\n' image | cmp - "$SANDBOX_TRACE"
grep -Fqx "native-image $HOME/browser-profile" "$RESULT"
test ! -L "$chrome_dir/SingletonLock"
test ! -L "$chrome_dir/SingletonSocket"
grep -Fxq keep "$chrome_dir/SingletonCookie"
status=0
SANDBOX_RESULT=7 sh launch || status=$?
test "$status" -eq 7
grep -Fqx "native-image $HOME/browser-profile" "$RESULT"
SANDBOX_RESULT=125 sh launch
grep -Fqx "local,id=profile,path=$HOME/browser-profile,security_model=none,writeout=immediate" "$RESULT"
cmp "$HOME/profile.ext4" "$HOME/browser-profile/migrated"
rm "$browser/profile-9p"
if sh launch 2>/dev/null; then exit 1; fi
rm -r "$HOME/browser-profile"

# 在讀取第一份核對清單時切換兩個套件連結。該次啟動仍須沿用原先兩個版本。
mkdir "$DATA/webview-releases/next" "$DATA/browser-releases/next"
cat > bin/awk <<'SH'
#!/bin/sh
for last do :; done
case "$last" in
    */browser-releases/first/SHA256SUMS)
        rm "$DATA/webview-vm" "$DATA/browser"
        ln -s "$DATA/webview-releases/next" "$DATA/webview-vm"
        ln -s "$DATA/browser-releases/next" "$DATA/browser"
        ;;
esac
exec "$REAL_AWK" "$@"
SH
chmod +x bin/awk
shared
test "$(readlink "$DATA/webview-vm")" = "$DATA/webview-releases/next"
test "$(readlink "$DATA/browser")" = "$DATA/browser-releases/next"

# 原生 Chrome 直接建立桌面工作階段，無須安裝虛擬機套件。
rm "$DATA/browser" "$DATA/webview-vm"
touch ns/pid ns/net
for program in google-chrome-stable Xtigervnc socat matchbox-window-manager; do
    touch "bin/$program"
    chmod +x "bin/$program"
done
printf '#!/bin/sh\necho native > "$RESULT"\n' > native
chmod +x native
sh launch
test "$(cat "$RESULT")" = native
echo 'Chrome 核心選擇、新舊及不完整套件、OTA 切換與原生工作階段均通過。'
