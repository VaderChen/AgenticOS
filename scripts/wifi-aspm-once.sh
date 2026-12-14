#!/bin/sh
# AgenticOS GRUB 單次 Wi-Fi 電源管理測試。預設只檢查。重啟由操作者另行安排。
set -eu
umask 077
export LC_ALL=C
entry=agenticos-wifi-aspm-once
state=.agenticos-wifi-aspm
die() { printf '%s\n' "$1" >&2; exit 1; }

# 只接受正在執行的核心及相同的參數，保留原本的根磁碟與所有 initrd。
render() {
    awk -v id="$entry" '
        NR==FNR {
            sub(/^BOOT_IMAGE=[^ ]+ /,""); gsub(/[[:space:]]+/," "); active=$0; next
        }
        /^menuentry / {
            count++; copy=1
            print "menuentry \"AgenticOS Wi-Fi ASPM test\" --id " id " {"
            next
        }
        copy && $1=="linux" {
            if ($2!="/boot/vmlinuz-lts" || $0 ~ /pcie_aspm/) exit 2
            args=$0; sub(/^[[:space:]]*linux[[:space:]]+[^[:space:]]+[[:space:]]+/,"",args)
            gsub(/[[:space:]]+/," ",args)
            if (args!=active) exit 3
            kernel++; print $0 " pcie_aspm.policy=performance"; next
        }
        copy && $1=="initrd" && NF>1 { init++ }
        copy { print }
        copy && /^}/ { copy=0; end++ }
        END { if (count!=1 || kernel!=1 || init!=1 || end!=1) exit 4 }
    ' "$1" grub.cfg
}
next_entry() {
    env_text=$(grub-editenv grubenv list) || return 1
    printf '%s\n' "$env_text" | sed -n 's/^next_entry=//p'
}
restore() {
    test -f "$state/custom.cfg.bak" || die '找不到測試前的選單備份'
    next=$(next_entry)
    if [ "$next" = "$entry" ]; then
        grub-editenv grubenv unset next_entry
        next=$(next_entry)
        test -z "$next" || die '未能取消單次選單'
    fi
    if ! cmp -s custom.cfg "$state/custom.cfg.bak"; then
        cmp -s custom.cfg "$state/expected" || die '選單已有其他變更，保留現況與備份'
        cp -p "$state/custom.cfg.bak" "$state/restore"
        mv "$state/restore" custom.cfg
    fi
    cmp -s custom.cfg "$state/custom.cfg.bak" || die '還原驗證失敗'
    for f in expected custom.cfg.bak restore pending; do
        if [ -f "$state/$f" ]; then unlink "$state/$f"; fi
    done
    rmdir "$state"
    echo '原自訂選單已核對，沒有保留 Wi-Fi 測試項目'
}
prepare() {
    test -f custom.cfg && test ! -L custom.cfg || die '需要既有的普通 custom.cfg 檔案'
    test ! -e "$state" || die '已有測試紀錄，請先還原'
    grep -q 'source .*custom.cfg' grub.cfg && grep -q 'set default="0"' grub.cfg &&
        grep -q 'save_env .*next_entry' grub.cfg || die '不支援這份 GRUB 設定'
    if grep -Fq "$entry" custom.cfg grub.cfg; then die '選單識別碼已使用'; fi
    next=$(next_entry)
    test -z "$next" || die '已有其他單次開機排程'
    tmp=$(mktemp -d)
    trap 'for f in original candidate; do if [ -f "$tmp/$f" ]; then unlink "$tmp/$f"; fi; done; rmdir "$tmp"' EXIT
    cp -p custom.cfg "$tmp/original"
    cp -p custom.cfg "$tmp/candidate"
    echo >> "$tmp/candidate"
    render "$2" >> "$tmp/candidate" || die '開機參數不符或無法唯一選定核心'
    grub-script-check "$tmp/candidate"
    if [ "$1" = check ]; then echo '單次選單語法與核心參數通過，未寫入開機設定'; return; fi
    cmp -s custom.cfg "$tmp/original" || die '選單已變更'
    mkdir "$state"
    cp -p "$tmp/original" "$state/custom.cfg.bak"
    cp -p "$tmp/candidate" "$state/expected"
    cp -p "$state/expected" "$state/pending"
    next=$(next_entry)
    if [ -n "$next" ]; then restore; die '單次排程已變更'; fi
    mv "$state/pending" custom.cfg
    if ! grub-editenv grubenv set "next_entry=$entry" ||
        ! next=$(next_entry) || [ "$next" != "$entry" ]; then
        restore
        die '設定單次開機失敗'
    fi
    echo '已指定下一次開機測試，尚未重啟。測試後執行 restore。'
}
main() {
    cd /boot/grub
    case "${1:-check}" in
        check|prepare) prepare "${1:-check}" /proc/cmdline ;;
        restore) restore ;;
        *) die '用法  wifi-aspm-once.sh [check|prepare|restore]' ;;
    esac
}
main "$@"
