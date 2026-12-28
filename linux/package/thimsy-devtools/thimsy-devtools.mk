################################################################################
#
# thimsy-devtools
#
################################################################################

# Test programs for dev images only (configs/fragments/features/devtools.fragment, "# tiers:
# dev"; DECISIONS.md CU-TOOLS-OVZ-1): the overlay's Phase 0 programs (tools/overlay-z,
# docs/linux/overlay.md section 12), the GPU Lock Test (tools/gpu-lock-test, overlay.md 8.1) and
# boot-clock (tools/boot-clock), which S00devlog runs once per start for tools/boot_times.py.
#
# Their source is in this external tree (linux/tools/, MIT), published with the rest of linux/ at
# the tag, so a local site is enough (IMPLEMENTATION.md E.3), as for thimsy-padd. The site is
# linux/tools; only the folders below are built. The version is the commit (build.sh passes
# THIMSY_GIT_SHA), so every commit is synced again.
THIMSY_DEVTOOLS_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_DEVTOOLS_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/tools
THIMSY_DEVTOOLS_SITE_METHOD = local
THIMSY_DEVTOOLS_LICENSE = MIT
THIMSY_DEVTOOLS_LICENSE_FILES = overlay-z/LICENSE gpu-lock-test/LICENSE boot-clock/LICENSE
THIMSY_DEVTOOLS_DEPENDENCIES = host-pkgconf libdrm libegl libgles libgbm thimsy-sdl2

THIMSY_DEVTOOLS_DIRS = overlay-z gpu-lock-test boot-clock

# The Makefiles' own build-host memory guard is for hand builds; Buildroot's job has its own.
THIMSY_DEVTOOLS_MAKE_OPTS = \
	$(TARGET_CONFIGURE_OPTS) \
	PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
	MEM_FLOOR_KB=0 \
	PREFIX=/usr

define THIMSY_DEVTOOLS_BUILD_CMDS
	$(foreach d,$(THIMSY_DEVTOOLS_DIRS), \
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/$(d) $(THIMSY_DEVTOOLS_MAKE_OPTS) O=$(@D)/out/$(d) all$(sep))
endef

define THIMSY_DEVTOOLS_INSTALL_TARGET_CMDS
	$(foreach d,$(THIMSY_DEVTOOLS_DIRS), \
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/$(d) $(THIMSY_DEVTOOLS_MAKE_OPTS) O=$(@D)/out/$(d) \
			DESTDIR=$(TARGET_DIR) install$(sep))
endef

$(eval $(generic-package))
