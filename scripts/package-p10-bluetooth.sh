#!/bin/sh
# P10 共用既有的 QEMU，此包只包含藍牙客體核心、唯讀系統與啟動程式。
set -eu
cd "$(dirname "$0")/.."
. ./scripts/build-env.sh
source=linux/bluetooth/guest
helper=${1:-dist/linux-ARM64/agenticos-bluetooth}
out=${2:-dist/AgenticOS-Bluetooth-TB-X705F.tar.gz}
test -x "$helper"; test -d "$(dirname "$out")"
work=$(mktemp -d "${TMPDIR:-/tmp}/agenticos-bluetooth.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/context" "$work/payload" "$work/kernel-context"
cp "$source/Kernel.Containerfile" "$source/radio.config" "$work/kernel-context/"
docker build --platform linux/arm64 -f "$work/kernel-context/Kernel.Containerfile" --output "type=local,dest=$work/kernel" "$work/kernel-context"
cp "$source/Runtime.Containerfile" "$source/init" "$source/fstab" "$source/agent-session" "$source/smd-vhci.c" "$source/events.c" "$source/port-output.c" "$work/context/"
cp "$helper" "$work/context/agenticos-bluetooth"
docker build --platform linux/arm64 -f "$work/context/Runtime.Containerfile" --output "type=local,dest=$work/payload" "$work/context"
mv "$work/kernel/kernel" "$work/payload/"
cp "$source/start" "$work/payload/"
(cd "$work/payload" && if command -v sha256sum >/dev/null; then sha256sum kernel system.img start; else shasum -a 256 kernel system.img start; fi > SHA256SUMS)
COPYFILE_DISABLE=1 tar -czf "$work/archive" -C "$work/payload" .
dest=$(mktemp "$out.XXXXXX"); cp "$work/archive" "$dest"; chmod 644 "$dest"; mv -f "$dest" "$out"
