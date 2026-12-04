#!/bin/sh
# 在一次性的 Alpine 容器執行。使用本機正式索引安裝桌面，以獨立測試金鑰驗證升級。
set -eu
arch=$(apk --print-arch)
repo="/media/agenticos-packages/repository/$arch"
index="$repo/Packages.adb"
install -m644 /trust/package.rsa.pub /etc/apk/keys/
pkg() { apk --network=no --repositories-file /dev/null -X "$index" "$@"; }
pkg add agenticos-desktop
/opt/agenticos/agenticos --version
test -r /opt/agenticos/apps/counter.aosapp
test -x /usr/local/sbin/agenticos-package-update
pkg info -e agenticos-desktop
/usr/local/sbin/agenticos-package-update check
pkg add agenticos-network
test "$(stat -c '%u:%g:%a' /var/lib/agenticos-dev/apk/network)" = 0:0:755
su -s /bin/sh agenticos -c 'curl --version && ip -br addr show lo && ss -lnt && free -m && lsblk --version'
pkg del agenticos-network
pkg del agenticos-desktop
test ! -e /opt/agenticos/agenticos

pkg add agenticos-toolchain
sysroot=/var/lib/agenticos-dev/toolchains/current
for dev in null zero urandom; do test -e "$sysroot/dev/$dev"; done
echo 'int main(void) { return 0; }' > "$sysroot/work/smoke.c"
echo 'fn main() {}' > "$sysroot/work/smoke.rs"
chroot "$sysroot" /usr/bin/gcc /work/smoke.c -o /tmp/test-c
chroot "$sysroot" /usr/bin/rustc /work/smoke.rs -o /tmp/test-rs
chroot "$sysroot" /tmp/test-c
chroot "$sysroot" /tmp/test-rs
pkg del agenticos-toolchain

# 驗證不同版號的依賴升級與簽章，測試用金鑰在容器外另行產生。
testdir=$(mktemp -d)
trap 'rm -rf "$testdir"' EXIT
repo="$testdir/repository/$arch"
index="$repo/Packages.adb"
mkdir -p "$repo" "$testdir/root/usr/share"
publish() {
    rev=$1
    echo "$rev" > "$testdir/root/usr/share/test-revision"
    apk mkpkg --files "$testdir/root" --sign-key /testkeys/test.rsa \
        --info "arch:$arch" --info name:agenticos-test-lib --info "version:1.0-r$rev" \
        -o "$repo/agenticos-test-lib-1.0-r$rev.apk"
    apk --keys-dir /testkeys mkndx --sign-key /testkeys/test.rsa -o "$index" "$repo"/*.apk
}
apk mkpkg --sign-key /testkeys/test.rsa --info "arch:$arch" --info name:agenticos-test \
    --info version:1-r0 --info depends:agenticos-test-lib -o "$repo/agenticos-test-1-r0.apk"
publish 0
if pkg add agenticos-test >/dev/null 2>&1; then echo '未信任的套件不應通過' >&2; exit 1; fi
install -m644 /testkeys/test.rsa.pub /etc/apk/keys/
pkg add agenticos-test
test "$(cat /usr/share/test-revision)" = 0
publish 1
pkg upgrade agenticos-test agenticos-test-lib
test "$(cat /usr/share/test-revision)" = 1
pkg del agenticos-test
test ! -e /usr/share/test-revision
echo "$arch 套件安裝、相依升級、移除及簽章驗證通過"
