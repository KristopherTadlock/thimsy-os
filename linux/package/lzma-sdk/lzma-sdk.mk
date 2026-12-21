################################################################################
#
# lzma-sdk
#
################################################################################

# The LZMA SDK's C sources for Nano's 7z browsing (NanoArchive.cpp; the
# catch-up's ARCHIVE package, docs/linux/DECISIONS.md CU-ARCHIVE). The same
# sources Android builds as its liblzma module: AOSP's external/lzma (SDK 19.00,
# its METADATA) at the Android 14 tag, so NanoArchive.cpp compiles on Linux
# against the API it compiles against on Android (CU-ARCHIVE-1). Pinned
# to the android-14.0.0_r1 tag's commit (read 2026-12-08), not the
# movable tag.
# TODO(G10): compare with the external/lzma revision of the AOSP tree that
# builds nano-144 (repo info) and pin that commit if it differs.
LZMA_SDK_VERSION = 91e14e92397f14056d597b9a4e3ce81759d7b827
LZMA_SDK_SITE = https://android.googlesource.com/platform/external/lzma
LZMA_SDK_SITE_METHOD = git
LZMA_SDK_LICENSE = Public Domain
LZMA_SDK_LICENSE_FILES = NOTICE
LZMA_SDK_INSTALL_STAGING = YES

# build/Makefile compiles Android's file list (external/lzma/C/Android.bp) with
# Android's -D_7ZIP_ST; the host suite runs the same file
# (nano/test/host/archive/archive.mk). The library is liblzmasdk.so.19: xz's
# liblzma, which other packages link, keeps its name (CU-ARCHIVE-3).
LZMA_SDK_MAKE_OPTS = \
	-f $(BR2_EXTERNAL_THIMSY_PATH)/package/lzma-sdk/build/Makefile \
	SRC=$(@D)/C \
	BUILD_DIR=$(@D)/thimsy-build \
	CC="$(TARGET_CC)" \
	AR="$(TARGET_AR)" \
	CFLAGS="$(TARGET_CFLAGS)" \
	LDFLAGS="$(TARGET_LDFLAGS)" \
	PREFIX=/usr

define LZMA_SDK_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(LZMA_SDK_MAKE_OPTS) shared
endef

define LZMA_SDK_INSTALL_STAGING_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(LZMA_SDK_MAKE_OPTS) DESTDIR=$(STAGING_DIR) install-dev
endef

define LZMA_SDK_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(LZMA_SDK_MAKE_OPTS) DESTDIR=$(TARGET_DIR) install-lib
endef

$(eval $(generic-package))
