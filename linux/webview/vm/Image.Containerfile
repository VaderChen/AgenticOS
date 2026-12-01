ARG ENGINE
FROM ${ENGINE} AS runtime
COPY guest-init /sbin/agenticos-web-init
FROM alpine:3.24.4 AS fs
RUN apk add --no-cache e2fsprogs e2fsprogs-extra
COPY --from=runtime / /os/
COPY image-font-cache /tmp/image-font-cache
RUN sh /tmp/image-font-cache /os
RUN mkdir /out && size=$(du -sm /os | cut -f1) && truncate -s "$((size * 12 / 10 + 80))M" /out/web.ext4 && mkfs.ext4 -q -F -m 0 -L AGENTICWEB -d /os /out/web.ext4 && e2fsck -fp /out/web.ext4 && resize2fs -M /out/web.ext4
FROM scratch
COPY --from=fs /out/ /
