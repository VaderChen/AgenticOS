#!/usr/bin/env bash
# 從本機 arm64 測試容器產生獨立磁碟，過程中不執行 APK。
set -euo pipefail
[[ $# == 6 ]] || { echo "用法 $0 本機映像 agenticos 轉換器.jar 執行環境.tar.zst 範例.apk 磁碟.qcow2" >&2; exit 2; }
for input in "$2" "$3" "$4" "$5"; do
    [[ "$input" = /* && -f "$input" ]] || { echo "需要檔案絕對路徑 $input" >&2; exit 1; }
done
[[ ! -e "$6" && ! -L "$6" ]] || { echo "輸出已存在" >&2; exit 1; }
tmp=$(mktemp "$6.XXXXXXXX")
trap 'rm -f "$tmp" "$tmp.qcow2"' EXIT
docker run --rm --pull never --network none --security-opt no-new-privileges --platform linux/arm64 -u 0:0 \
    -v "$2:/opt/agenticos/agenticos:ro" \
    -v "$3:/usr/lib/apklayer/runtime/dex2jvm/dex2jvm.jar:ro" \
    -v "$4:/bundle.tar.zst:ro" -v "$5:/samples/test.apk:ro" "$1" bash -euo pipefail -c '
mkdir /rootfs
tar -C / -cf - usr bin sbin lib etc home opt var samples bundle.tar.zst | tar -C /rootfs -xf -
mkdir -p /rootfs/{dev,proc,sys,run,tmp,root}
chmod 1777 /rootfs/tmp
truncate -s 9G /disk
mke2fs -q -t ext4 -d /rootfs -F /disk >&2
gzip -1c /disk' | gzip -dc > "$tmp"
[[ $(wc -c <"$tmp") -eq 9663676416 ]]
# 外接磁碟不一定支援稀疏檔案，保留壓縮後的唯讀基底。
qemu-img convert -c -f raw -O qcow2 "$tmp" "$tmp.qcow2"
qemu-img check -f qcow2 "$tmp.qcow2"
ln "$tmp.qcow2" "$6"
