#!/bin/sh
# 在獨立目錄驗證完整包、增量包、錯誤基底與回復。需 Linux 的 cp 與 mv。
set -eu
source=${1:?請指定 install-webview}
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
printf '錯誤版本\n' > patch/start
tar -czf invalid.tgz -C patch .
if sh install invalid.tgz; then exit 1; fi
[ "$(readlink -f data/webview-vm)" = "$new" ]
sh install full.tgz
if sh install invalid.tgz; then exit 1; fi
[ "$(readlink -f data/webview-vm)" = "$old" ]
echo 'WebView 增量安裝、共用檔案、重試、錯誤基底、內容校驗與回復通過。'

if [ "$(id -u)" = 0 ]; then
    # 在一般 Linux CI 也能驗證 ARM64 遷移及 X64 的分流。只修改隔離目錄裡的模擬板型。
    mkdir -p mock-bin full/p10-tcg
    cat >mock-bin/uname <<'EOF'
#!/bin/sh
cat "$TEST_ARCH_FILE"
EOF
    chmod 755 mock-bin/uname
    TEST_ARCH_FILE=$work/arch
    export TEST_ARCH_FILE PATH="$work/mock-bin:$PATH"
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
