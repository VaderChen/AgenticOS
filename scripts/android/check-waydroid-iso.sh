#!/bin/sh
# 唯讀核對標準 ISO 內的兩種核心與 Alpine 離線套件。沒有載入模組或啟動容器。
set -eu
if [ "$#" -eq 0 ]; then
    echo "用法  sh $0 標準安裝映像.iso [...]" >&2
    exit 2
fi
command -v bsdtar >/dev/null || { echo '需要 libarchive 的 bsdtar' >&2; exit 2; }

kernel_report() {
    awk '
        /^CONFIG_/ { split($0,kv,"="); cfg[kv[1]]=kv[2] }
        END {
            if (!("CONFIG_NAMESPACES" in cfg) && !("CONFIG_CGROUPS" in cfg)) {
                print "無法辨識核心設定" > "/dev/stderr"; exit 1
            }
            n=split("ANDROID_BINDER_IPC ANDROID_BINDERFS ANDROID_BINDER_DEVICES MEMFD_CREATE ASHMEM CGROUPS NAMESPACES USER_NS PID_NS NET_NS IPC_NS UTS_NS BLK_DEV_LOOP FUSE_FS EXT4_FS OVERLAY_FS VETH BRIDGE TUN DRM COMPAT IA32_EMULATION", keys, " ")
            for (i=1; i<=n; i++) {
                key="CONFIG_" keys[i]
                printf "  %s=%s\n",key,(key in cfg ? cfg[key] : "未啟用或未列出")
            }
        }'
}

for iso do
    test -f "$iso" || { echo "找不到映像 $iso" >&2; exit 1; }
    printf '\n%s\n' "$iso"
    files=$(bsdtar -tf "$iso")
    live=$(printf '%s\n' "$files" | grep -E '^boot/config-[^/]+$') || { echo '缺少開機核心設定' >&2; exit 1; }
    printf '%s\n' "$live" | while IFS= read -r file; do
        echo "開機核心 $file"
        bsdtar -xOf "$iso" "$file" | kernel_report
    done
    packages=$(printf '%s\n' "$files" | sed -n 's|^agenticos-offline/repository/[^/]*/\([^/]*\.apk\)$|\1|p')
    kernels=$(printf '%s\n' "$files" | grep -E '^agenticos-offline/repository/[^/]+/linux-lts-[0-9][^/]*\.apk$') || { echo '缺少離線核心套件' >&2; exit 1; }
    printf '%s\n' "$kernels" | while IFS= read -r file; do
        echo "離線安裝核心 $file"
        bsdtar -xOf "$iso" "$file" | bsdtar -xOf - 'boot/config-*' | kernel_report
    done
    echo '離線套件庫清單（不代表已安裝）'
    for pkg in alpine-base openrc waydroid waydroid-openrc dbus dnsmasq gbinder-python iptables kmod lxc py3-dbus py3-gobject3 py3-pyclip python3 weston; do
        found=$(printf '%s\n' "$packages" | grep -E "^$pkg-[0-9]" || true)
        printf '  %s\n' "${found:-未收錄 $pkg}"
    done
done
