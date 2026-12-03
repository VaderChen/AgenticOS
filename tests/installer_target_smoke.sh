#!/bin/sh
# 使用兩個普通檔案模擬兩顆磁碟，讓驗收能在沒有 root 的主機執行。
set -eu
repo=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
installer=${1:-$repo/linux/installer/live}
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
mkdir -p "$fixture/dev"
for name in disk-a disk-z; do
    sysdir="$fixture/sys/block/$name"
    mkdir -p "$sysdir/holders"
    printf '0\n' > "$sysdir/ro"
    printf '41943040\n' > "$sysdir/size"
    printf '25\n' > "$sysdir/diskseq"
    touch "$fixture/dev/$name"
done
printf 'GPT\n' > "$fixture/dev/disk-z"
blkid() { if [ -s "$1" ]; then echo 'PTTYPE="gpt"'; fi; }

# 保留正式候選清單及選擇邏輯，僅替換本測試用的裝置、sysfs 路徑和型別。
sed -n '/^candidates() [({]$/,/^[)}]$/p' "$installer" |
    sed -e "s|/sys/block/|$fixture/sys/block/|g" \
        -e "s|/dev/|$fixture/dev/|g" \
        -e 's/\[ -b "\$dev" \]/[ -f "$dev" ]/' > "$fixture/candidates.sh"
[ -s "$fixture/candidates.sh" ]
. "$fixture/candidates.sh"

expected="$fixture/dev/disk-a  20 GiB  #25"
selection=$(candidates)
[ "$selection" = "$expected" ]
dev=${selection%% *}
candidates > "$fixture/fresh"
grep -Fxq "$selection" "$fixture/fresh"
[ "$dev" = "$fixture/dev/disk-a" ]
