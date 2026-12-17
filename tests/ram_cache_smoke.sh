#!/bin/sh
# 在已啟用桌面的 Linux 站台，以管理員身分確認容量、隔離與讀寫。
set -eu
dir=/run/.agenticos-cache
awk -v d="$dir" '$2==d {print; n++; ok=($1=="agenticos-cache" && $3=="tmpfs" &&
    $4 ~ /,nosuid,/ && $4 ~ /,nodev,/ && $4 ~ /,noexec,/)}
    END {exit !(n==1 && ok)}' /proc/mounts
mib=64
if [ -f /etc/agenticos/ram-cache-mib ]; then mib=$(cat /etc/agenticos/ram-cache-mib); fi
test "$mib" -ge 64 && test "$mib" -le 256
df -Pk "$dir" | awk -v mib="$mib" 'NR==2 {print; ok=($2==mib*1024)} END {exit !ok}'
test "$(stat -c %u:%a "$dir")" = 0:711
for owner in root agenticos agenticos-browser; do
    uid=$(id -u "$owner" 2>/dev/null) || continue
    test "$(stat -c %u:%a "$dir/$owner")" = "$uid:700"
    su -s /bin/sh -c '
        set -eu
        dir=/run/.agenticos-cache
        if [ "$(id -u)" != 0 ]; then
            test ! -r "$dir/root" && test ! -w "$dir/root" || exit 1
        fi
        f=$(mktemp "$dir/$(id -un)/.probe.XXXXXXXX")
        trap '\''rm -f "$f"'\'' EXIT
        echo agenticos > "$f"
        test "$(cat "$f")" = agenticos
    ' "$owner"
done
echo '記憶體快取容量、權限與讀寫通過'
