################################################################################
#
# libthimsy-plane
#
################################################################################

# libthimsy-plane (docs/linux/overlay.md 2A, 10; docs/linux/global-shaders.md 3,
# 12; SHADER-PKG): the hook inside each game, as
# /usr/lib/thimsy/libthimsy-plane.so. thimsy-session's ShaderPreload module
# puts it in a game's LD_PRELOAD (overlay.md 4.2), never /etc/ld.so.preload, so
# no other program of the image loads it. Staging gets the library and
# thimsy/plane.h for the programs that link it (Thimsy's SDL, RetroArch).
#
# Its source is in this external tree (linux/src/libthimsy-plane/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3). The version is the commit, so each
# commit is synced again (build-integration-3).
LIBTHIMSY_PLANE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
LIBTHIMSY_PLANE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/libthimsy-plane
LIBTHIMSY_PLANE_SITE_METHOD = local
# The hook compiles libthimsy-shade's sources in, with nano/shade's shared
# model, detector, bundle reader, chain planner and GL runner (Apache-2.0 OR
# MIT, so the MIT hook may: I5). nano/LICENSE,
# the Apache-2.0 text, comes from the nano tarball for legal-info.
LIBTHIMSY_PLANE_LICENSE = MIT, Apache-2.0 or MIT (nano/shade: the shared model, the pixel-grid detector, the border ring reader, the bundle reader, the chain planner and the GL runner)
LIBTHIMSY_PLANE_LICENSE_FILES = LICENSE nano-shared/LICENSE
LIBTHIMSY_PLANE_INSTALL_STAGING = YES
# libthimsy-shade's build directory holds the runner's sources and nano/shade
# (its post-rsync hook unpacks them), which the hook's Makefile compiles in.
LIBTHIMSY_PLANE_DEPENDENCIES = host-pkgconf libthimsy-shade libdrm libegl libgles libgbm

LIBTHIMSY_PLANE_NANO_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz
define LIBTHIMSY_PLANE_NANO_LICENSE_UNPACK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "libthimsy-plane: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the nano tarball"; exit 1; }
	rm -rf $(@D)/nano-shared
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(LIBTHIMSY_PLANE_NANO_TARBALL) -C $(@D)/nano-shared --strip-components=1 \
		nano-$(THIMSY_GIT_SHA)/LICENSE
endef
LIBTHIMSY_PLANE_POST_RSYNC_HOOKS += LIBTHIMSY_PLANE_NANO_LICENSE_UNPACK

# The hook's own Makefile (the host build), with the target's compiler, flags
# and pkg-config. As for libthimsy-shade: no memory floor or nice/prlimit
# wrapper (build.sh guards the image build), warnings not errors
# (CU-SHADER-PKG-6). Recursive (=), because libthimsy-shade's recipe is read
# after this one.
LIBTHIMSY_PLANE_COMMON_OPTS = \
	SHADE=$(LIBTHIMSY_SHADE_DIR) \
	NANO_SHADE=$(LIBTHIMSY_SHADE_DIR)/nano-shared/shade \
	MEM_FLOOR_KB=0 \
	CC_RUN= \
	WARN="-Wall -Wextra -Wshadow"
LIBTHIMSY_PLANE_MAKE_OPTS = \
	$(LIBTHIMSY_PLANE_COMMON_OPTS) \
	O=$(@D)/build \
	CC="$(TARGET_CC)" \
	PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
	REL_FLAGS="$(TARGET_CFLAGS) -fPIC -fvisibility=hidden"

define LIBTHIMSY_PLANE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(LIBTHIMSY_PLANE_MAKE_OPTS) all
endef

define LIBTHIMSY_PLANE_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build/rel/libthimsy-plane.so $(STAGING_DIR)/usr/lib/thimsy/libthimsy-plane.so
	$(INSTALL) -D -m 0644 $(@D)/include/thimsy/plane.h $(STAGING_DIR)/usr/include/thimsy/plane.h
endef

# The refresh-lock and bfi markers (parity item 15: Cap::Bfi, no refresh check) (nano/platform/linux/Capabilities.h: /usr/share/thimsy/features/<name>):
# Cap::RefreshLock shows Refresh Rate Lock's rows (settings.d/colour.inc) once a game's mode set
# follows the lock too, which is this hook's (PLANE-DISPLAY, CU-PLANE-DISPLAY-4); Nano's own mode
# pick is DISPLAY-2's (CU-DISPLAY-2-9). Installed here at the wave 3 merge (CU-WAVE3-4).
define LIBTHIMSY_PLANE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build/rel/libthimsy-plane.so $(TARGET_DIR)/usr/lib/thimsy/libthimsy-plane.so
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/refresh-lock
	touch $(TARGET_DIR)/usr/share/thimsy/features/bfi
endef

# The armhf copy for 32-bit ports (overlay.md 4.2: "the armhf copy for 32-bit
# ports"), /usr/lib32/thimsy/libthimsy-plane.so, the path ShaderPreload and
# Launch name. Buildroot builds for one architecture, so this copy uses an
# armhf cross compiler and sysroot from outside the tree (Config.in). Off in
# every image until the image carries a 32-bit userland (armhf Mesa and SDL,
# which 32-bit ports need anyway): TODO.md, SHADER-PKG.
ifeq ($(BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF),y)
LIBTHIMSY_PLANE_ARMHF_CROSS = $(call qstrip,$(BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF_CROSS))
LIBTHIMSY_PLANE_ARMHF_SYSROOT = $(call qstrip,$(BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF_SYSROOT))
# pkgconf itself (not Buildroot's wrapper, which points at the aarch64 staging
# directory), pointed at the armhf sysroot.
LIBTHIMSY_PLANE_ARMHF_PKG_CONFIG = env \
	PKG_CONFIG_SYSROOT_DIR=$(LIBTHIMSY_PLANE_ARMHF_SYSROOT) \
	PKG_CONFIG_LIBDIR=$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)/usr/lib/pkgconfig:$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)/usr/share/pkgconfig:$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)/usr/lib/arm-linux-gnueabihf/pkgconfig \
	$(HOST_DIR)/bin/pkgconf
LIBTHIMSY_PLANE_ARMHF_MAKE_OPTS = \
	$(LIBTHIMSY_PLANE_COMMON_OPTS) \
	O=$(@D)/build-armhf \
	CC="$(LIBTHIMSY_PLANE_ARMHF_CROSS)gcc --sysroot=$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)" \
	PKG_CONFIG="$(LIBTHIMSY_PLANE_ARMHF_PKG_CONFIG)"

define LIBTHIMSY_PLANE_BUILD_ARMHF
	@command -v "$(LIBTHIMSY_PLANE_ARMHF_CROSS)gcc" >/dev/null || { \
		echo "libthimsy-plane: no armhf compiler $(LIBTHIMSY_PLANE_ARMHF_CROSS)gcc" \
			"(BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF_CROSS)"; exit 1; }
	@test -n "$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)" && \
		$(LIBTHIMSY_PLANE_ARMHF_PKG_CONFIG) --exists libdrm gbm egl glesv2 || { \
		echo "libthimsy-plane: the armhf sysroot '$(LIBTHIMSY_PLANE_ARMHF_SYSROOT)' has no libdrm, gbm," \
			"egl and glesv2 (BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF_SYSROOT)"; exit 1; }
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(LIBTHIMSY_PLANE_ARMHF_MAKE_OPTS) all
endef
LIBTHIMSY_PLANE_POST_BUILD_HOOKS += LIBTHIMSY_PLANE_BUILD_ARMHF

# Stripped with the armhf strip here; check-bin-arch skips the folder, as its
# files are meant for the other ABI.
define LIBTHIMSY_PLANE_INSTALL_ARMHF
	$(INSTALL) -D -m 0755 $(@D)/build-armhf/rel/libthimsy-plane.so \
		$(TARGET_DIR)/usr/lib32/thimsy/libthimsy-plane.so
	$(LIBTHIMSY_PLANE_ARMHF_CROSS)strip --strip-unneeded $(TARGET_DIR)/usr/lib32/thimsy/libthimsy-plane.so
endef
LIBTHIMSY_PLANE_POST_INSTALL_TARGET_HOOKS += LIBTHIMSY_PLANE_INSTALL_ARMHF
LIBTHIMSY_PLANE_BIN_ARCH_EXCLUDE = /usr/lib32/thimsy
endif

$(eval $(generic-package))
