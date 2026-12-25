################################################################################
#
# libthimsy-shade
#
################################################################################

# libthimsy-shade (docs/linux/global-shaders.md 5.1, 12; SHADER-PKG): the global
# shader runner, as a static library and headers in staging. Nothing goes into
# the target: libthimsy-plane compiles these sources into the hook itself (its
# Makefile reads them from this package's build directory, so both use one
# copy), and Nano's home (SH4) and Thimsy's SDL (SDL-PATCH) link the library.
#
# Its source is in this external tree (linux/src/libthimsy-shade/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3). The version is the commit, so each
# commit is synced again (build-integration-3).
LIBTHIMSY_SHADE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
LIBTHIMSY_SHADE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/libthimsy-shade
LIBTHIMSY_SHADE_SITE_METHOD = local
# nano/shade's files (the shared model GlobalShaderModel.h with
# GlobalShaderParams.inc, the pixel-grid detector PixelGrid.h and .c, the border
# ring's reader ThimsyGridBorder.h and .c, BorderGrid.h and .c that join the two,
# the bundle
# reader ShadeBundle.h, the chain planner ShadeChainPlan.h and the GL runner
# gl/ShadeGlRunner.c) are dual-licensed Apache-2.0 OR MIT, so the MIT runner may
# compile them (I5);
# nano/LICENSE (the Apache-2.0 text) comes with them for legal-info.
LIBTHIMSY_SHADE_LICENSE = MIT, Apache-2.0 or MIT (nano/shade: the shared model, the pixel-grid detector, the border ring reader, the bundle reader, the chain planner and the GL runner)
LIBTHIMSY_SHADE_LICENSE_FILES = LICENSE nano-shared/LICENSE
LIBTHIMSY_SHADE_INSTALL_STAGING = YES
LIBTHIMSY_SHADE_INSTALL_TARGET = NO
LIBTHIMSY_SHADE_DEPENDENCIES = libegl libgles

# nano/shade comes from the nano tarball linux/build.sh writes (the git archive
# thimsy-nano builds from), as thimsy-padd takes Nano's rule headers, so
# nothing untracked reaches the image.
LIBTHIMSY_SHADE_NANO_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz
define LIBTHIMSY_SHADE_NANO_SHADE_UNPACK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "libthimsy-shade: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the nano tarball"; exit 1; }
	rm -rf $(@D)/nano-shared
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(LIBTHIMSY_SHADE_NANO_TARBALL) -C $(@D)/nano-shared --strip-components=1 \
		nano-$(THIMSY_GIT_SHA)/shade nano-$(THIMSY_GIT_SHA)/LICENSE
	test -f $(@D)/nano-shared/shade/GlobalShaderModel.h
endef
LIBTHIMSY_SHADE_POST_RSYNC_HOOKS += LIBTHIMSY_SHADE_NANO_SHADE_UNPACK

# The library's own Makefile (the host build), with the target's compiler and
# flags. Its memory guard and nice/prlimit wrapper are for host builds beside an
# AOSP job; linux/build.sh guards the image build itself (tools/build_guard.sh),
# so the floor is 0 and the wrapper empty here. Warnings stay on but are not
# errors: a newer target compiler's new warning must not stop an image
# (CU-SHADER-PKG-6).
LIBTHIMSY_SHADE_MAKE_OPTS = \
	O=$(@D)/build \
	CC="$(TARGET_CC)" \
	AR="$(TARGET_AR)" \
	NANO_SHADE=$(@D)/nano-shared/shade \
	MEM_FLOOR_KB=0 \
	CC_RUN= \
	WARN="-Wall -Wextra -Wshadow -Wstrict-prototypes" \
	REL_FLAGS="$(TARGET_CFLAGS) -fPIC -fvisibility=hidden"

define LIBTHIMSY_SHADE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(LIBTHIMSY_SHADE_MAKE_OPTS) all
endef

# The headers go into thimsy/, with nano/shade's beside them: shade_core.h
# includes "GlobalShaderModel.h", "ShadeBundle.h" and "ShadeChainPlan.h", and
# shade_grid.h "BorderGrid.h", which includes "PixelGrid.h" and
# "ThimsyGridBorder.h", by their names.
LIBTHIMSY_SHADE_NANO_HEADERS = BorderGrid.h GlobalShaderModel.h GlobalShaderParams.inc PixelGrid.h \
	ShadeBundle.h ShadeChainPlan.h ThimsyGridBorder.h
define LIBTHIMSY_SHADE_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/build/rel/libthimsy-shade.a $(STAGING_DIR)/usr/lib/libthimsy-shade.a
	$(INSTALL) -d -m 0755 $(STAGING_DIR)/usr/include/thimsy
	$(INSTALL) -m 0644 $(@D)/include/thimsy/shade_core.h $(@D)/include/thimsy/shade_gl.h \
		$(@D)/include/thimsy/shade_grid.h $(@D)/include/thimsy/shade_store.h \
		$(STAGING_DIR)/usr/include/thimsy/
	$(INSTALL) -m 0644 $(addprefix $(@D)/nano-shared/shade/,$(LIBTHIMSY_SHADE_NANO_HEADERS)) \
		$(STAGING_DIR)/usr/include/thimsy/
endef

$(eval $(generic-package))
