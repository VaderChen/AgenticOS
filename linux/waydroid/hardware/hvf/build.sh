#!/bin/bash
# 只在新目錄建置 ARM64 HVF。使用官方來源封包和本機提供的建置依賴。
set -euo pipefail
umask 022
if [[ $# != 4 || ( $4 != reusable && $4 != native ) ]]; then
    echo "用法 $0 qemu-11.1.1.tar.xz Python套件目錄 輸出目錄 reusable|native" >&2
    exit 2
fi
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]]
here=$(cd "$(dirname "$0")" && pwd -P)
archive=$1
wheels=$(cd "$2" && pwd -P)
sha=079ffbff8a7111bbc89022107cbabf3bbfd614d5fc9d7cc675991196aca12482
[[ $(shasum -a 256 "$archive" | awk '{print $1}') == "$sha" ]] || {
    echo "QEMU 來源封包校驗失敗" >&2
    exit 1
}
mkdir -p "$3"
out=$(cd "$3" && pwd -P)
[[ ! -e "$out/qemu-system-aarch64" && ! -L "$out/qemu-system-aarch64" ]] || {
    echo "已有 QEMU，請改用新的建置目錄" >&2
    exit 1
}
work=$(mktemp -d "$out/hvf.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
tar -xf "$archive" -C "$work"
src="$work/qemu-11.1.1"
cp "$wheels"/{pip,setuptools}-*.whl "$src/python/wheels/"
patch -s -f -F 0 -d "$src" -p1 < "$here/reclaim.patch"
cp "$here/aos-frame.c" "$src/hw/misc/"
printf "\nsystem_ss.add(files('aos-frame.c'))\n" >> "$src/hw/misc/meson.build"
if [[ $4 == native ]]; then
    patch -s -f -F 0 -d "$src" -p1 < "$here/allocation.patch"
fi
cat > "$src/configs/devices/aarch64-softmmu/agenticos.mak" <<'EOF'
CONFIG_ARM_VIRT=y
CONFIG_VIRTIO_PCI=y
CONFIG_VIRTIO_9P=y
CONFIG_VIRTIO_BALLOON=y
CONFIG_VIRTIO_BLK=y
CONFIG_VIRTIO_GPU=y
CONFIG_VIRTIO_NET=y
CONFIG_VIRTIO_RNG=y
CONFIG_VIRTIO_SERIAL=y
EOF
brew_prefix=$(brew --prefix)
mkdir "$work/obj"
cd "$work/obj"
"$src/configure" --prefix="$out" --target-list=aarch64-softmmu \
    --without-default-devices --with-devices-aarch64=agenticos \
    --without-default-features --disable-download --disable-tcg --enable-hvf \
    --enable-pixman --enable-slirp --enable-zstd --enable-fdt=system --enable-virtfs \
    --disable-docs --disable-werror --disable-debug-info --python="$(command -v python3.14)" \
    --extra-cflags="-I$brew_prefix/include" --extra-ldflags="-L$brew_prefix/lib"
ninja -j "${JOBS:-6}" qemu-system-aarch64
strip -x qemu-system-aarch64
codesign --force --sign - --entitlements "$src/accel/hvf/entitlements.plist" qemu-system-aarch64
codesign --verify qemu-system-aarch64
./qemu-system-aarch64 --version
./qemu-system-aarch64 -device help > devices.txt
for device in aos-frame virtio-{9p,balloon,blk,gpu,net,rng,serial}-pci; do
    grep -Fq "\"$device\"" devices.txt
done
install -m 644 "$src/COPYING" "$out/COPYING.qemu"
install -m 755 qemu-system-aarch64 "$out/qemu-system-aarch64"
