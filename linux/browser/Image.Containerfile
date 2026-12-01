ARG ENGINE
FROM ${ENGINE} AS runtime
FROM alpine:3.24.4 AS fs
RUN apk add --no-cache e2fsprogs e2fsprogs-extra
COPY --from=runtime / /os/
COPY image-font-cache /tmp/image-font-cache
RUN sh /tmp/image-font-cache /os
RUN rm -f /os/etc/resolv.conf && ln -s /run/resolv.conf /os/etc/resolv.conf && \
    mkdir -p /out && size=$(du -sm /os | cut -f1) && truncate -s "$((size*12/10+80))M" /out/chrome.ext4 && \
    mkfs.ext4 -q -F -m 0 -L AGENTICCHROME -d /os /out/chrome.ext4 && e2fsck -fp /out/chrome.ext4 && resize2fs -M /out/chrome.ext4
FROM scratch
COPY --from=fs /out/ /
