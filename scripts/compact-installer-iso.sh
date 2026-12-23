#!/bin/sh
# 從已發行的標準版產生獨立精簡版。保留整個離線套件庫和原有開機項目。
set -eu
cd "$(dirname "$0")/.."
case "${1:-}" in ARM64) cpu=aarch64;; X64) cpu=x86_64;; *) exit 2;; esac
base="$PWD/dist/AgenticOS-$1-standard.iso"
out="$PWD/dist/AgenticOS-$1-compact.iso"
test -s "$base" && test ! -e "$out" || { echo "請確認標準版存在且輸出尚未存在" >&2; exit 1; }
work=$(mktemp -d "$PWD/build/compact-$1.XXXXXX")
trap 'rm -rf "$work"' EXIT
7zz x -bd -o"$work" "$base" agenticos.apkovl.tar.gz boot/modloop-lts boot/initramfs-lts 'boot/System.map-*' \
    "agenticos-offline/repository/$cpu/agenticos-desktop-*.apk" \
    "agenticos-offline/repository/$cpu/agenticos-fonts-*.apk" >/dev/null
docker run --rm --network none -v "$work:/work" -v "$PWD/linux/installer/live-assets:/live-assets:ro" \
    -v "$PWD/scripts/compact-installer-live.sh:/build-live:ro" agenticos-local-boot-tools:3.24.4 sh /build-live "$cpu"
docker run --rm --network none -v "$base:/base.iso:ro" -v "$work:/work" agenticos-local-iso-tools sh -ec '
    set -- /work/boot/System.map-*
    test "$#" = 1
    map=/boot/${1##*/}
    xorriso -indev /base.iso -outdev /work/installer.iso \
        -map /work/live.tar.gz /agenticos.apkovl.tar.gz \
        -map /work/initramfs /boot/initramfs-lts -map /work/modloop /boot/modloop-lts \
        -rm "$map" -- -map /work/symbols.gz "$map.gz" -boot_image any replay -commit'
# 逐一比對離線檔案，包含索引、韌體與工具，來源與產物均直接從 ISO 讀取。
python3 - "$base" "$work/installer.iso" <<'PY'
from pathlib import Path
import hashlib, subprocess, sys, tarfile
def offline(path):
    found = {}
    with subprocess.Popen(["bsdtar", "-cf", "-", "--format", "pax",
                           "--include", "agenticos-offline/*", "@" + str(path)], stdout=subprocess.PIPE) as source:
        with tarfile.open(fileobj=source.stdout, mode="r|") as stream:
            for member in stream:
                if member.isfile() and member.name.startswith("agenticos-offline/"):
                    found[member.name] = hashlib.sha256(stream.extractfile(member).read()).digest()
        if source.wait() or not any(n.endswith("/Packages.adb") for n in found):
            raise SystemExit("無法檢查離線套件庫")
    return found
a,b = map(Path, sys.argv[1:])
if b.stat().st_size * 5 > a.stat().st_size * 4:
    raise SystemExit("精簡版超過標準版的 80%")
files = offline(a)
if files != offline(b):
    raise SystemExit("離線套件庫內容有變動")
print(f"離線比對通過，共 {len(files)} 個檔案，容量為原版的 {b.stat().st_size/a.stat().st_size:.2%}")
PY
mv "$work/installer.iso" "$out"
