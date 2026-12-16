# 建置內容只需已核對的 apklayer Ubuntu 24.04 ARM64 套件，勿帶入專案或 APK。
FROM ubuntu:24.04
COPY apklayer_*.noble1_arm64.deb /tmp/
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends /tmp/*.deb weston libgl1-mesa-dri zstd fonts-dejavu-core && apt-get clean
USER ubuntu
ENV HOME=/home/ubuntu
