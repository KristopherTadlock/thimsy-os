################################################################################
#
# thimsy-shaders
#
################################################################################

# thimsy-shaders (docs/linux/global-shaders.md 5.1, 5.2, 12; SHADER-PKG): the six
# built-in global shaders as data bundles, one folder per type named as
# persist.gammaos.shader.type names it, in /usr/share/thimsy/shaders/builtin/.
# The hook's runner reads them there (libthimsy-plane's shade_pass.c), and Nano's
# Cap::GlobalShaders looks for crt-simple/manifest beside the hook
# (nano/platform/linux/Capabilities.cpp).
#
# Its source is in this external tree (linux/src/thimsy-shaders/), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3). The version is the commit, so each
# commit is synced again (build-integration-3).
THIMSY_SHADERS_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_SHADERS_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-shaders
THIMSY_SHADERS_SITE_METHOD = local
# CRT Simple, LCD3x, LCD and Blur Fill are GammaOS's base renderengine filters
# ported line for line and keep that code's Apache-2.0 (each pass file's
# header); 4:3 and 8:7 Cropped and the manifests are Thimsy's own (MIT). The
# Apache-2.0 text is nano/LICENSE, from the nano tarball.
THIMSY_SHADERS_LICENSE = MIT (the crop kernels, the manifests), Apache-2.0 (CRT Simple, LCD3x, LCD and Blur Fill, from GammaOS)
THIMSY_SHADERS_LICENSE_FILES = LICENSE nano-shared/LICENSE

THIMSY_SHADERS_NANO_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz
define THIMSY_SHADERS_NANO_LICENSE_UNPACK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-shaders: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the nano tarball"; exit 1; }
	rm -rf $(@D)/nano-shared
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(THIMSY_SHADERS_NANO_TARBALL) -C $(@D)/nano-shared --strip-components=1 \
		nano-$(THIMSY_GIT_SHA)/LICENSE
endef
THIMSY_SHADERS_POST_RSYNC_HOOKS += THIMSY_SHADERS_NANO_LICENSE_UNPACK

# The folder is replaced whole, so a type removed from the source does not stay
# in an incremental build. Each bundle is flat: a manifest and its pass files.
# The licence texts go beside the bundles, as Apache-2.0 asks for a copy with
# the files. crt-simple/manifest must be there: Cap::GlobalShaders reads it.
THIMSY_SHADERS_DEST = $(TARGET_DIR)/usr/share/thimsy/shaders
define THIMSY_SHADERS_INSTALL_TARGET_CMDS
	rm -rf $(THIMSY_SHADERS_DEST)/builtin
	$(INSTALL) -d -m 0755 $(THIMSY_SHADERS_DEST)/builtin
	cd $(@D)/builtin && for d in */; do \
		$(INSTALL) -d -m 0755 $(THIMSY_SHADERS_DEST)/builtin/$$d && \
		$(INSTALL) -m 0644 $$d* $(THIMSY_SHADERS_DEST)/builtin/$$d || exit 1; \
	done
	$(INSTALL) -m 0644 $(@D)/LICENSE $(THIMSY_SHADERS_DEST)/LICENSE.MIT
	$(INSTALL) -m 0644 $(@D)/nano-shared/LICENSE $(THIMSY_SHADERS_DEST)/LICENSE.Apache-2.0
	test -f $(THIMSY_SHADERS_DEST)/builtin/crt-simple/manifest
endef

$(eval $(generic-package))
