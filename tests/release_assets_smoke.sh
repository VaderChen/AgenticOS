#!/bin/sh
# 以獨立暫存目錄驗證正式版本的映像共用，不需要實機或系統權限。
set -eu
source=${1:?請指定 compact-system-images}
binary=$(readlink -f "${2:?請指定 sparse-image}")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
tmp=$(readlink -f "$tmp")
root=$tmp/data
mkdir -p "$root"
sed -e "s|^base=/var/lib/agenticos-dev$|base=$root|" -e "s|^tool=/opt/agenticos/sparse-image$|tool=$tmp/check|" "$source" > "$tmp/compact"
cat > "$tmp/check" <<WRAPPER
#!/bin/sh
[ "\$1" = --same-model ] || { echo '不應執行稀疏化' >&2; exit 9; }
exec "$binary" "\$@"
WRAPPER
chmod 755 "$tmp/check"
id() { printf '%064d' "$1"; }
release() {
    dir="$root/$1-releases/$(id "$2")"
    mkdir -p "$dir"
    printf 'Linux kernel\n' > "$dir/kernel"
    printf 'initrd\n' > "$dir/initramfs"
    printf 'system\n' > "$dir/$3"
    printf 'profile\n' > "$dir/profile.ext4"
    chmod 755 "$dir/kernel"
    touch -t 202601020304.05 "$dir/kernel" "$dir/initramfs" "$dir/$3" "$dir/profile.ext4"
    (cd "$dir" && sha256sum ./kernel initramfs "./$3" profile.ext4 > SHA256SUMS)
}
release browser 1 chrome.ext4
release webview 2 web.ext4
release webview 3 web.ext4
a="$root/browser-releases/$(id 1)"
b="$root/webview-releases/$(id 2)"
c="$root/webview-releases/$(id 3)"
cp -a "$b" "$root/webview-releases/local-qa"
ln -s "$c" "$root/webview-releases/$(id 4)"
chmod 600 "$c/initramfs"
sh "$tmp/compact" --share-only webview "$(id 3)"
test "$a/kernel" -ef "$c/kernel"
test ! "$a/kernel" -ef "$b/kernel"
test "$b/web.ext4" -ef "$c/web.ext4"
test ! "$b/initramfs" -ef "$c/initramfs"
test ! "$b/profile.ext4" -ef "$c/profile.ext4"
test ! "$b/SHA256SUMS" -ef "$c/SHA256SUMS"
test ! "$b/web.ext4" -ef "$root/webview-releases/local-qa/web.ext4"
sh "$tmp/compact" --share-only
test "$a/kernel" -ef "$b/kernel"
test "$a/initramfs" -ef "$b/initramfs"
test ! "$b/initramfs" -ef "$c/initramfs"
sh "$tmp/compact" --share-only > "$tmp/repeat"
test ! -s "$tmp/repeat"
# 即使兩個檔案相同，也要核對清單本身所宣告的 SHA-256。
for n in 5 6; do
    release browser "$n" chrome.ext4
    dir="$root/browser-releases/$(id "$n")"
    printf 'broken\n' > "$dir/chrome.ext4"
    touch -t 202601020304.05 "$dir/chrome.ext4"
done
sh "$tmp/compact" --share-only
test ! "$root/browser-releases/$(id 5)/chrome.ext4" -ef "$root/browser-releases/$(id 6)/chrome.ext4"
echo '相同映像與跨元件核心共用、不同權限、SHA 錯誤、QA 版本及單版安裝驗證通過。'
