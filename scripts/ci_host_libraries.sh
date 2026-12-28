#!/usr/bin/env bash
# The libraries and tools the host tests need, on Ubuntu 24.04: for the jobs of .github/workflows/host-tests.yml, and
# for a machine that builds an image and so runs its tests first (tests/before_build.sh). One list: a library only one
# job had would make the other skip its tests. .devcontainer/Dockerfile installs the same ones
# (tests/unit/test_before_build.py).
#
#   scripts/ci_host_libraries.sh           installs them
#   scripts/ci_host_libraries.sh --check   installs nothing, and fails naming what is missing (tests/image.sh)
#
# Each line: the package, then how --check finds it, whatever package it came in: a program (cmd:), a pkg-config
# name (pc:), a header (h:), or one of some files (file:). github: what GitHub's runners already have, which is
# checked and not installed.
# busybox: the init and card scripts' tests run under its sh, the devices' shell, when it is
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

list='
build-essential          cmd:g++
cmake                    cmd:cmake
pkg-config               cmd:pkg-config
python3                  cmd:python3
util-linux               cmd:unshare
busybox-static           cmd:busybox
glslang-tools            cmd:glslangValidator
device-tree-compiler     cmd:fdtoverlay
locales                  cmd:locale-gen
zstd                     cmd:zstd
unzip                    cmd:unzip
xz-utils                 cmd:xz
u-boot-tools             cmd:mkimage
libssl-dev               pc:openssl
zlib1g-dev               pc:zlib
libpng-dev               pc:libpng
libfreetype-dev          pc:freetype2
libcurl4-openssl-dev     pc:libcurl
libegl-dev               pc:egl
libgles-dev              pc:glesv2
libegl-mesa0             file:/usr/lib/*/libEGL_mesa.so.0:/usr/lib*/libEGL_mesa.so.0
libgl1-mesa-dri          file:/usr/lib/*/dri/swrast_dri.so:/usr/lib*/dri/swrast_dri.so
libdrm-dev               pc:libdrm
libgbm-dev               pc:gbm
libavcodec-dev           pc:libavcodec
libavformat-dev          pc:libavformat
libavutil-dev            pc:libavutil
libswscale-dev           pc:libswscale
libswresample-dev        pc:libswresample
libarchive-dev           pc:libarchive
libasound2-dev           pc:alsa
libfuse3-dev             pc:fuse3
libpoppler-cpp-dev       pc:poppler-cpp
libgtest-dev             pc:gtest
libtinyxml2-dev          pc:tinyxml2
libjpeg-turbo8-dev       pc:libjpeg
libwebp-dev              pc:libwebp
libgif-dev               h:gif_lib.h
libavif-dev              pc:libavif
libdbus-1-dev            pc:dbus-1
libglib2.0-dev           pc:glib-2.0
libsdl2-dev              pc:sdl2
apache2-bin              file:/usr/sbin/apache2
proftpd-core             file:/usr/sbin/proftpd
github:attr              cmd:setfattr
github:curl              cmd:curl
github:e2fsprogs         cmd:mke2fs
github:fdisk             cmd:sfdisk
github:git               cmd:git
github:openjdk-17-jdk-headless cmd:javac
github:openssl           cmd:openssl
'
packages() { printf '%s' "$list" | awk 'NF { print $1 }'; }

if [ "${1:-}" = --check ]; then
  missing=()
  there() {   # there HOW
    local f
    case "$1" in
      cmd:javac) command -v javac || [ -x "${JAVA_HOME:-}/bin/javac" ] ;;
      cmd:*) command -v "${1#cmd:}" || [ -x "/usr/sbin/${1#cmd:}" ] || [ -x "/sbin/${1#cmd:}" ] ;;
      pc:*) pkg-config --exists "${1#pc:}" ;;
      h:*) printf '#include <stdio.h>\n#include <%s>\n' "${1#h:}" | g++ -E -x c++ - ;;
      file:*)
        # shellcheck disable=SC2086 # the words are globs
        for f in $(printf '%s' "${1#file:}" | tr : ' '); do [ ! -e "$f" ] || return 0; done
        return 1 ;;
      *) echo "ci_host_libraries.sh: how to find $1?" >&2; exit 2 ;;
    esac
  }
  while read -r package how; do
    [ -z "$package" ] || there "$how" >/dev/null 2>&1 || missing+=("${package#github:}")
  done <<<"$list"
  locale -a 2>/dev/null | grep -qix 'de_DE.utf-\?8' || missing+=("the locale de_DE.UTF-8 (sudo locale-gen de_DE.UTF-8)")
  if [ ${#missing[@]} -gt 0 ]; then
    echo "the tests need what is not installed here (Ubuntu's names):" >&2
    printf '  %s\n' "${missing[@]}" >&2
    exit 1
  fi
  exit 0
fi

sudo systemctl mask proftpd.service proftpd.socket
sudo apt-get update -q
# shellcheck disable=SC2046 # a word each
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends $(packages | grep -v '^github:')
sudo locale-gen de_DE.UTF-8
