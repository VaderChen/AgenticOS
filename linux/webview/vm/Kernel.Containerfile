FROM alpine:3.24.4 AS build
RUN apk add --no-cache linux-virt busybox-static kmod cpio zstd xz
COPY init build-init /src/
ARG EXTRA_MODULES
RUN EXTRA_MODULES="$EXTRA_MODULES" sh /src/build-init
FROM scratch
COPY --from=build /out/ /
