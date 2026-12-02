FROM alpine:3.24.4 AS build
RUN apk add --no-cache build-base openssl gmp-dev mpc1-dev mpfr-dev bc openssl-dev elfutils-dev elfutils pahole perl flex bison bash xz patch zstd cpio linux-headers diffutils findutils mawk gzip musl-dev libcap-dev bpftool busybox-static curl
COPY init build-p10-kernel /src/
RUN sh /src/build-p10-kernel && rm -rf /work /early
FROM scratch
COPY --from=build /out/ /
