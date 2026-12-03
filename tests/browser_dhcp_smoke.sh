#!/bin/sh
# 在獨立掛載及網路命名空間驗證正常租約與區網租約的切換。
set -eu
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
exec unshare --mount --net sh -eu -c '
    mount -t tmpfs tmpfs /run
    touch /run/cmdline
    mount --bind /run/cmdline /proc/cmdline
    ip link add qa0 type dummy
    ip link set qa0 up
    export interface=qa0 ip=192.0.2.5 mask=24
    export router=192.0.2.1 dns=192.0.2.53
    "$1" bound
    ip route show default | grep -q "via 192.0.2.1 dev qa0"
    grep -qx "nameserver 192.0.2.53" /run/resolv.conf

    unset router dns
    "$1" renew
    test -z "$(ip route show default)"
    test -f /run/resolv.conf && test ! -s /run/resolv.conf
    ip route get 192.0.2.99 | grep -q "dev qa0"

    export router=192.0.2.2 dns=192.0.2.54
    "$1" renew
    ip route show default | grep -q "via 192.0.2.2 dev qa0"
    grep -qx "nameserver 192.0.2.54" /run/resolv.conf
    echo "Chrome 客體可在有閘道與僅限區網的租約之間切換。"
' sh "$root/linux/browser/dhcp"
