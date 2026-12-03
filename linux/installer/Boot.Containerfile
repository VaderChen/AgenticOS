ARG ALPINE_VERSION=3.24.4
FROM alpine:${ALPINE_VERSION}
RUN apk --update-cache add alpine-conf openssl mkinitfs squashfs-tools kmod pigz
