FROM alpine:3.24.4 AS kernel
RUN apk add --no-cache build-base bc bison flex perl openssl-dev elfutils-dev gzip xz findutils diffutils
# 固定核心原始碼與 kernel.org 發行雜湊，虛擬硬體所需的驅動直接編入核心。
ADD --checksum=sha256:ec20b4abccab56c0656ae93aa869d650b3436edb6a88cf557b66fb44911811a9 https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.18.66.tar.xz /src/linux.tar.xz
RUN cd /src && tar -xJf linux.tar.xz && rm linux.tar.xz
WORKDIR /src/linux-6.18.66
COPY radio.config /src/radio.config
RUN KCONFIG_ALLCONFIG=/src/radio.config make -s ARCH=arm64 allnoconfig && \
    for option in BT BT_BREDR BT_LE BT_HIDP BT_HCIVHCI INPUT_EVDEV HID_GENERIC UHID \
        CRYPTO_DRBG CRYPTO_JITTERENTROPY CRYPTO_CMAC CRYPTO_ECDH CRYPTO_USER_API_HASH \
        CRYPTO_USER_API_SKCIPHER VIRTIO_MMIO VIRTIO_CONSOLE VIRTIO_BLK HW_RANDOM_VIRTIO \
        EXT4_FS SQUASHFS_LZ4 SERIAL_AMBA_PL011_CONSOLE; do \
        grep -qx "CONFIG_${option}=y" .config || { echo "缺少核心設定 $option" >&2; exit 1; }; done && \
    grep -qx 'CONFIG_HZ=100' .config && \
    make -s -j"$(nproc)" ARCH=arm64 Image.gz && mkdir /out && cp arch/arm64/boot/Image.gz /out/kernel
FROM scratch
COPY --from=kernel /out/ /
