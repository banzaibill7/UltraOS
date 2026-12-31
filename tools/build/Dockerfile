# UltraOS a0.2 — Container reprodutivel de build (Fase 2 / 3A / XMB)
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    gcc-aarch64-linux-gnu \
    libc6-dev-arm64-cross \
    squashfs-tools \
    u-boot-tools \
    cpio \
    dosfstools \
    mtools \
    python3 \
    python3-pil \
    fonts-dejavu-core \
    zstd \
    device-tree-compiler \
    git \
    curl \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
