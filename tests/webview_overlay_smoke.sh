#!/bin/sh
# 在獨立目錄驗證完整包、增量包、錯誤基底與回復。需 Linux 的 cp 與 mv。
set -eu
source=${1:?請指定 install-webview}
repo=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
work=$(readlink -f "$work")
sed -e "s|^data=/var/lib/agenticos-dev$|data=$work/data|" \
    -e "s|^board=/etc/tablet-board$|board=$work/tablet-board|" \
    -e "s|/opt/agenticos/|$work/tools/|g" -e '/^    chown -Rh 0:0 /d' "$source" > "$work/install"
cd "$work"
mkdir -p full/host/lib patch
uname -m > full/architecture
printf '模擬器\n' > full/host/emulator
ln -s ../emulator full/host/lib/link
printf '核心\n' > full/kernel
printf '系統碟\n' > full/web.ext4
printf '開機環境\n' > full/initramfs
printf '原版\n' > full/start
(cd full && sha256sum ./architecture ./host/emulator ./kernel ./web.ext4 ./initramfs ./start > SHA256SUMS)
tar -czf full.tgz -C full .
sh install full.tgz
old=$(readlink -f data/webview-vm)
(cd full && sha256sum ./kernel ./initramfs ./web.ext4) > patch/BASE_SHA256SUMS
printf '新版\n' > patch/start
printf '新版開機環境\n' > patch/initramfs
(awk '$2!="./start" && $2!="./initramfs"' full/SHA256SUMS; cd patch && sha256sum ./start ./initramfs ./BASE_SHA256SUMS) > patch/SHA256SUMS
tar -czf patch.tgz -C patch .
sh install patch.tgz
new=$(readlink -f data/webview-vm)
[ "$new" != "$old" ] && [ "$new/web.ext4" -ef "$old/web.ext4" ]
[ "$new/host/emulator" -ef "$old/host/emulator" ] && [ -L "$new/host/lib/link" ]
[ ! "$new/start" -ef "$old/start" ] && [ ! "$new/initramfs" -ef "$old/initramfs" ]
(cd "$old" && sha256sum -c SHA256SUMS >/dev/null)
(cd "$new" && sha256sum -c SHA256SUMS >/dev/null)
sh install patch.tgz
[ "$(readlink -f data/webview-vm)" = "$new" ]
# 不完整清單即使列出的 SHA 仍正確，也不能取代目前可啟動的版本。
cp patch/SHA256SUMS original-manifest
awk '$2!="./start"' original-manifest > patch/SHA256SUMS
tar -czf partial.tgz -C patch .
sh install full.tgz
if sh install partial.tgz; then exit 1; fi
[ "$(readlink -f data/webview-vm)" = "$old" ]
cp original-manifest patch/SHA256SUMS
sh install patch.tgz
printf '錯誤版本\n' > patch/start
tar -czf invalid.tgz -C patch .
if sh install invalid.tgz; then exit 1; fi
[ "$(readlink -f data/webview-vm)" = "$new" ]
sh install full.tgz
if sh install invalid.tgz; then exit 1; fi
[ "$(readlink -f data/webview-vm)" = "$old" ]
echo 'WebView 增量安裝、共用檔案、重試、錯誤基底、內容校驗與回復通過。'

# 小型基底使用自己的校驗碼，執行原封裝程式及安裝器。新版與舊版應可互相切換。
mkdir -p fixture/scripts fixture/linux/webview/vm tick
cp "$repo/scripts/package-p10-webview-update.sh" fixture/scripts/
cp "$repo/linux/webview/vm/start" fixture/linux/webview/vm/
(cd full && sha256sum kernel) > fixture/linux/webview/vm/p10-kernel-base.sha256
printf '相容核心\n' > tick/kernel
printf '無網卡的開機環境\n' > tick/initramfs
cp full/initramfs patch/initramfs
printf '繪圖更新\n' > suffix
cat suffix >> patch/initramfs
(cd patch && sha256sum ./initramfs) > patch/SHA256SUMS
cat tick/initramfs suffix > expected-webview
for version in old new; do
    if [ "$version" = new ]; then printf '含網卡的開機環境\n' > tick/chrome-initramfs; fi
    for graphics in - patch; do
        archive="$version-$graphics.tgz"
        sh fixture/scripts/package-p10-webview-update.sh full "$graphics" tick "$archive"
        sh install "$archive"
        installed=$(readlink -f data/webview-vm)
        (cd "$installed" && sha256sum -c SHA256SUMS >/dev/null)
        cmp tick/kernel "$installed/p10-tcg/kernel"
        expected=tick/initramfs
        if [ "$graphics" = patch ]; then expected=expected-webview; fi
        cmp "$expected" "$installed/p10-tcg/initramfs"
        if [ "$version" = new ]; then
            cmp tick/chrome-initramfs "$installed/p10-tcg/chrome-initramfs"
            grep -Fq '  ./p10-tcg/chrome-initramfs' "$installed/SHA256SUMS"
        else
            [ ! -e "$installed/p10-tcg/chrome-initramfs" ]
        fi
    done
done
sh install old-patch.tgz
[ ! -e data/webview-vm/p10-tcg/chrome-initramfs ]
echo 'P10 新舊核心增量的封裝、內容校驗、繪圖更新隔離與回復通過。'

if [ "$(id -u)" = 0 ]; then
    # 在一般 Linux CI 也能驗證 ARM64 遷移及 X64 的分流。只修改隔離目錄裡的模擬板型。
    mkdir -p full/p10-tcg
    # Alpine 的 ash 可能直接執行內建 uname，因此在測試用安裝器注入架構資料來源。
    sed 's/uname -m/cat "$TEST_ARCH_FILE"/g' install > install-arch
    mv install-arch install
    TEST_ARCH_FILE=$work/arch
    export TEST_ARCH_FILE
    echo aarch64 >arch
    cp arch full/architecture
    cp full/kernel full/p10-tcg/kernel
    cp full/initramfs full/p10-tcg/initramfs
    (cd full && sha256sum ./architecture ./host/emulator ./kernel ./web.ext4 ./initramfs ./start \
        ./p10-tcg/kernel ./p10-tcg/initramfs > SHA256SUMS)
    tar -czf tablet.tgz -C full .
    board=$work/tablet-board
    valid() { printf 'BOARD=TB-X705F\n' > "$board"; chmod 600 "$board"; }
    stays_private() {
        sh install tablet.tgz
        [ "$(stat -Lc %a "$board")" = 600 ]
    }
    valid
    sh install full.tgz
    [ "$(stat -c %a "$board")" = 600 ]
    sh install tablet.tgz
    [ "$(stat -c %a "$board")" = 644 ]
    valid
    printf 'OTHER=private\n' >> "$board"
    stays_private
    printf 'BOARD=TB-\000X705F\n' > "$board"
    stays_private
    printf 'BOARD=TB-X705F\n\n' > "$board"
    stays_private
    printf 'BOARD=TB-X705F' > "$board"
    stays_private
    printf 'BOARD=$(id)\n' > "$board"
    stays_private
    valid
    mv "$board" real-board
    ln -s real-board "$board"
    stays_private
    rm "$board"
    ln real-board "$board"
    stays_private
    rm real-board
    chown 65534:65534 "$board"
    stays_private
    chown 0:0 "$board"
    echo x86_64 >arch
    stays_private
    echo '板型檔權限遷移、額外或二進位資料、符號與硬連結、非 root 擁有者及架構分流通過。'
fi
