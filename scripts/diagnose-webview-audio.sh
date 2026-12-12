#!/bin/sh
# 在有問題的 AgenticOS 桌面終端執行。僅讀取硬體與啟動狀態，不讀取瀏覽內容或序號。
set -u
export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin LC_ALL=C
report() {
    printf '\n[%s]\n' "$1"
}
probe() {
    start=$(cut -d' ' -f1 /proc/uptime)
    timeout 12 "$@" 2>&1
    rc=$?
    end=$(cut -d' ' -f1 /proc/uptime)
    awk -v a="$start" -v b="$end" -v rc="$rc" 'BEGIN{printf "exit=%s elapsed=%.2fs\n",rc,b-a}'
}
report '系統'
uname -mr
for f in sys_vendor product_name; do
    if [ -r "/sys/class/dmi/id/$f" ]; then cat "/sys/class/dmi/id/$f"; fi
done
awk -F': ' '/model name/{print $2; exit}' /proc/cpuinfo
grep -E '^(MemTotal|MemAvailable|SwapFree):' /proc/meminfo
report '顯示與音訊 PCI 控制器'
for d in /sys/bus/pci/devices/*; do
    [ -r "$d/class" ] || continue
    case "$(cat "$d/class")" in
        0x03*|0x0401*|0x0403*) ;;
        *) continue ;;
    esac
    driver=$(readlink "$d/driver" || :)
    printf '%s %s %s %s %s\n' "${d##*/}" "$(cat "$d/class")" "$(cat "$d/vendor")" "$(cat "$d/device")" "${driver##*/}"
done
report 'ALSA'
for f in /proc/asound/cards /proc/asound/pcm;do
    if [ -r "$f" ];then cat "$f";else echo "無法讀取 $f";fi
done
for f in /dev/snd/controlC* /dev/snd/pcm* /dev/dri/renderD* /dev/kvm; do
    if [ -e "$f" ]; then ls -l "$f";fi
done
report '桌面音訊查詢'
monitor=/usr/local/bin/agenticos-monitor
if [ "$(id -u)" = 0 ] && id agenticos >/dev/null 2>&1; then
    probe su -s /bin/sh agenticos -c "$monitor audio-devices --ui"
else
    probe "$monitor" audio-devices --ui
fi
report 'WebView 啟動器（當前身分的探測結果）'
launch=/usr/local/libexec/agenticos-webview-launch
if [ "$(id -u)" = 0 ] && command -v setpriv >/dev/null && id -g nobody >/dev/null 2>&1; then
    probe setpriv --reuid 65534 --regid render --groups render --no-new-privs "$launch" --probe
else
    probe "$launch" --probe
fi
report '使用中的 WebView 與虛擬機（開啟程式時執行）'
for p in /proc/[0-9]*/comm;do
    read -r name < "$p" 2>/dev/null || continue
    case "$name" in
        agenticos-webvi*|WPEWebProcess*|WebKitWebProces*|qemu-system-*)
            echo "$name"
            dir=${p%/comm}
            if [ -r "$dir/maps" ];then
                awk '/(_dri|libEGL|libnvidia|libGLX).*\.so/{print $NF}' "$dir/maps" | sort -u
            fi
            for fd in "$dir"/fd/*;do
                device=$(readlink "$fd" 2>/dev/null) || continue
                case "$device" in /dev/dri/renderD*|/dev/kvm|/dev/nvidia[0-9]*) echo "$device";;esac
            done | sort -u ;;
    esac
done
