#!/usr/bin/env bash
# The libraries the host tests build against, for the jobs of .github/workflows/host-tests.yml
# (Ubuntu 24.04). One list: a library only one job had would make the other skip its tests.
# busybox-static: the init and card scripts' tests run under its sh, the devices' shell, when it is
# there (linux/tools/check_rcs.py), and under dash otherwise. glslang-tools: the converted custom
# shaders of YabaSanshiro 2 are compiled (tests/unit/test_yabasanshiro2.py). device-tree-compiler:
# fdtoverlay, for the merge check of the RG Cube's board overlay (tests/unit/test_dtbo.py). locales,
# for German: the shader bundles' numbers keep their '.' where the decimal point is a comma
# (nano/test/unit/shaderc/ShadeBundle_test.cpp, linux/src/libthimsy-shade/tests/core_test.c).
# libegl-mesa0, libgl1-mesa-dri: Mesa's software driver, on which the global shaders' GL tests draw
# (linux/src/libthimsy-shade's check-gl).
# libsdl2-dev: the dev images' test programs are compiled (linux/tools/gpu-lock-test and overlay-z).
# zstd, unzip, xz-utils: the mods read and write the image's payloads with them (tests/e2e/modrun.py).
# u-boot-tools: mkimage, with which a boot FIT is really built (linux/tests/test_fit.py).
# apache2-bin, proftpd-core: a WebDAV and an FTP server, which thimsy-sharefs's test starts itself on
# 127.0.0.1 (linux/src/thimsy-sharefs/tests/servers). Masked, so ProFTPD's package starts none of its own.
set -euo pipefail

sudo systemctl mask proftpd.service proftpd.socket
sudo apt-get update -q
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends \
  build-essential cmake pkg-config python3 util-linux busybox-static glslang-tools device-tree-compiler locales \
  zstd unzip xz-utils u-boot-tools \
  libssl-dev zlib1g-dev libpng-dev libfreetype-dev \
  libcurl4-openssl-dev libegl-dev libgles-dev libegl-mesa0 libgl1-mesa-dri libdrm-dev libgbm-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libswresample-dev \
  libarchive-dev libasound2-dev libfuse3-dev libpoppler-cpp-dev libgtest-dev \
  libtinyxml2-dev libjpeg-turbo8-dev libwebp-dev libgif-dev libavif-dev libdbus-1-dev \
  libglib2.0-dev libsdl2-dev \
  apache2-bin proftpd-core
sudo locale-gen de_DE.UTF-8
