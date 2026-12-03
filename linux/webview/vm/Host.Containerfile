FROM alpine:3.24.4
ARG EMULATOR=qemu-system-aarch64
RUN apk add --no-cache "$EMULATOR" slirp4netns && mkdir -p /out
