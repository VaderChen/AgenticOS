#!/bin/sh
# 以測試子程序模擬 QEMU 的串列連線，涵蓋連線和程序分別先結束的情形。
set -eu
bin=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
host=
cleanup() {
    for f in "$work/child.pid" "$work/holder.pid"; do
        if [ -s "$f" ]; then kill -KILL "$(cat "$f")" 2>/dev/null || true; fi
    done
    if [ -n "$host" ]; then kill -KILL "$host" 2>/dev/null || true; wait "$host" 2>/dev/null || true; fi
    rm -rf "$work"
}
trap cleanup EXIT
cd "$work"
mkdir apps home
touch firmware
export HOME="$work/home" PATH="$work:$PATH"
export AGENTICOS_X64_UEFI="$work/firmware" AGENTICOS_X64_VARS="$work/firmware"
cat > qemu-system-x86_64 <<'GUEST'
#!/bin/sh
echo $$ > child.pid
case "$SCENARIO" in
    normal)
        exit 0 ;;
    abnormal)
        sleep 15 & echo $! > holder.pid
        exit 23 ;;
    eof)
        exec 3>&- ;;
    invalid)
        printf '\245\132X\377\377' >&3 ;;
    *)
        printf '\245\132F\000\000' >&3
        reply=$(dd bs=1 count=3 <&3 2>/dev/null | od -An -tx1 | tr -d ' \n')
        [ "$reply" = a55a26 ] || exit 31
        touch ready ;;
esac
exec sleep 15
GUEST
chmod +x qemu-system-x86_64
for SCENARIO in INT TERM HUP normal eof invalid abnormal; do
    export SCENARIO
    "$bin" --arch X64 >out 2>err & host=$!
    case "$SCENARIO" in
        INT|TERM|HUP)
            tries=0
            until [ -e ready ]; do
                kill -0 "$host"; tries=$((tries+1)); [ "$tries" -lt 100 ]; sleep 0.05
            done
            child=$(cat child.pid)
            kill -STOP "$child"; kill -CONT "$child"
            kill -CHLD "$host"
            sleep 0.05
            kill -0 "$child"
            kill -"$SCENARIO" "$host"
            ;;
    esac
    tries=0
    while kill -0 "$host" 2>/dev/null; do
        tries=$((tries+1)); [ "$tries" -lt 100 ] || { cat err >&2; exit 1; }
        sleep 0.05
    done
    rc=0; wait "$host" || rc=$?; host=
    case "$SCENARIO" in
        invalid) [ "$rc" -ne 0 ]; grep -q '無效的封包長度' err ;;
        abnormal) [ "$rc" -ne 0 ]; grep -q '23' err ;;
        *) [ "$rc" -eq 0 ] ;;
    esac
    if kill -0 "$(cat child.pid)" 2>/dev/null; then exit 1; fi
    if [ -s holder.pid ]; then kill "$(cat holder.pid)" 2>/dev/null || true; fi
    rm -f ready child.pid holder.pid
    echo "通過 $SCENARIO"
done
