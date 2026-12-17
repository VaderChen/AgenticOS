#!/bin/sh
# 以 root 執行，參數為 OpenRC 腳本、測試執行檔與監視器的絕對路徑。
set -eu
exec unshare --mount --propagation private /bin/sh -eu -c '
    mount -t tmpfs -o size=1m tmpfs /etc/agenticos
    if grep -q "^agenticos-cache /run/\.agenticos-cache " /proc/mounts; then umount -l /run/.agenticos-cache; fi
    mount -t tmpfs -o size=1m tmpfs /run
    . "$1"
    prepare_ram_cache
    touch /run/.agenticos-cache/.isolated-resize-test
    "$2"
    test "$(cat /etc/agenticos/ram-cache-mib)" = 128
    prepare_ram_cache
    umount /run/.agenticos-cache
    prepare_ram_cache
    df -Pk /run/.agenticos-cache | grep -w 131072
    "$3" memory-status --json | grep -o "\"ram_cache\":{[^}]*}" | grep 134217728
    umount /run/.agenticos-cache
    echo 257 >/etc/agenticos/ram-cache-mib
    prepare_ram_cache
    df -Pk /run/.agenticos-cache | grep -w 65536
' sh "$@"
