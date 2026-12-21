################################################################################
#
# thimsy-ziparchive
#
################################################################################

# AOSP's libziparchive for Nano's zip browsing, extraction and Compress to Zip
# (NanoArchive.cpp; the catch-up's ARCHIVE package, docs/linux/DECISIONS.md
# CU-ARCHIVE). The library Android links (gammaos-nano's shared_libs), at the
# Android 14 tag, so NanoArchive.cpp is the same file on both builds
# (CU-ARCHIVE-1). Pinned to the android-14.0.0_r1 tag's commit (read
# 2026-12-08), not the movable tag.
# TODO(G10): compare with the system/libziparchive revision of the AOSP tree
# that builds nano-144 (repo info) and pin that commit if it differs.
THIMSY_ZIPARCHIVE_VERSION = f3ee062b6f56f0bfb1add915a17f245376bd7155
THIMSY_ZIPARCHIVE_SITE = https://android.googlesource.com/platform/system/libziparchive
THIMSY_ZIPARCHIVE_SITE_METHOD = git
THIMSY_ZIPARCHIVE_LICENSE = Apache-2.0 (libziparchive), MIT (the Thimsy build file and libbase/liblog stand-ins)
# The repository has no licence file of its own; every source carries the
# Apache-2.0 notice. Thimsy's MIT files are in this folder (shim/, build/),
# published with the repository (decision I41).
THIMSY_ZIPARCHIVE_LICENSE_FILES = include/ziparchive/zip_archive.h
THIMSY_ZIPARCHIVE_INSTALL_STAGING = YES
THIMSY_ZIPARCHIVE_DEPENDENCIES = zlib

# build/Makefile compiles Android's five sources (libziparchive's Android.bp,
# with its flags: C++2a, ZLIB_CONST, 64-bit offsets, incfs support off) against
# shim/private (MIT stand-ins for the libbase and liblog headers they include),
# into libziparchive.so.0. The host suite runs the same file
# (nano/test/host/archive/archive.mk). Staging gets the three public headers
# under /usr/include/ziparchive, the three stand-ins they include
# (android-base/macros.h, android-base/off64_t.h, gtest/gtest_prod.h) under
# /usr/include/thimsy-ziparchive, and ziparchive.pc naming both
# (CU-ARCHIVE-2).
THIMSY_ZIPARCHIVE_MAKE_OPTS = \
	-f $(BR2_EXTERNAL_THIMSY_PATH)/package/thimsy-ziparchive/build/Makefile \
	SRC=$(@D) \
	BUILD_DIR=$(@D)/thimsy-build \
	CXX="$(TARGET_CXX)" \
	AR="$(TARGET_AR)" \
	CXXFLAGS="$(TARGET_CXXFLAGS)" \
	LDFLAGS="$(TARGET_LDFLAGS)" \
	PREFIX=/usr \
	VERSION=$(THIMSY_ZIPARCHIVE_VERSION)

define THIMSY_ZIPARCHIVE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(THIMSY_ZIPARCHIVE_MAKE_OPTS) shared
endef

define THIMSY_ZIPARCHIVE_INSTALL_STAGING_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(THIMSY_ZIPARCHIVE_MAKE_OPTS) DESTDIR=$(STAGING_DIR) install-dev
endef

define THIMSY_ZIPARCHIVE_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(THIMSY_ZIPARCHIVE_MAKE_OPTS) DESTDIR=$(TARGET_DIR) install-lib
endef

$(eval $(generic-package))
