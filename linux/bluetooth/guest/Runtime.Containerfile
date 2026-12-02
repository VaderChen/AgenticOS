FROM alpine:3.24.4 AS binaries
RUN apk add --no-cache build-base linux-headers
COPY smd-vhci.c events.c port-output.c /src/
RUN mkdir /out && \
    cc -O2 -Wall -Wextra -Werror /src/smd-vhci.c -o /out/smd-vhci && \
    cc -O2 -Wall -Wextra -Werror /src/events.c -o /out/bt-events && \
    cc -O2 -Wall -Wextra -Werror /src/port-output.c -o /out/bt-port-output && strip /out/*

FROM alpine:3.24.4 AS system
RUN apk add --no-cache bluez dbus
COPY --from=binaries /out/* /usr/bin/
COPY agenticos-bluetooth /usr/bin/agenticos-bluetooth
COPY agent-session /usr/sbin/agent-session
COPY init /init
COPY fstab /etc/fstab
RUN mkdir -p /var/lib/bluetooth /dev /run /sys /proc && \
    ln -sf /var/lib/bluetooth/.machine-id /etc/machine-id && \
    printf '[General]\nName=AgenticOS\nDiscoverableTimeout=120\nPairableTimeout=120\n[Policy]\nAutoEnable=true\n' >/etc/bluetooth/main.conf && \
    sed 's/^AutoEnable=true$/AutoEnable=false/' /etc/bluetooth/main.conf >/etc/bluetooth/powered-off.conf

FROM alpine:3.24.4 AS archive
RUN apk add --no-cache squashfs-tools sfdisk
COPY --from=system / /rootfs/
# 唯讀系統以固定 PARTUUID 開機，原本的 ext4 配對碟可獨立更新。
RUN mkdir /out && mksquashfs /rootfs /tmp/root.sqfs -noappend -no-progress -comp lz4 -Xhc -b 64K && \
    sectors=$((($(stat -c %s /tmp/root.sqfs) + 511) / 512)) && \
    truncate -s $(((sectors + 8) * 512)) /out/system.img && \
    printf 'label: dos\nlabel-id: 0xa65b7001\nunit: sectors\n\nstart=8, size=%s, type=83\n' "$sectors" | sfdisk /out/system.img && \
    dd if=/tmp/root.sqfs of=/out/system.img bs=4096 seek=1 conv=notrunc status=none
FROM scratch
COPY --from=archive /out/ /
