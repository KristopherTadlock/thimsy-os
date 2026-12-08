################################################################################
#
# thimsy-stage
#
################################################################################

# thimsy-stage (IMPLEMENTATION.md F.3, docs/linux/overlay.md phase O1): the
# per-launch supervisor thimsy-session starts as /usr/bin/thimsy-stage.
#
# Its source is in this external tree (linux/src/thimsy-stage/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory and the sources are synced again: Buildroot
# rsyncs a local site only once per build directory (build-integration-3).
THIMSY_STAGE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_STAGE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-stage
THIMSY_STAGE_SITE_METHOD = local
# RetroArch's pause rule is Nano's NanoRetroArchCmd.h, which is MIT (its SPDX
# line) unlike the rest of nano/, so the program stays single-licence (I5).
THIMSY_STAGE_LICENSE = MIT
THIMSY_STAGE_LICENSE_FILES = LICENSE
THIMSY_STAGE_DEPENDENCIES = libthimsy
THIMSY_STAGE_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF -DTHIMSY_NANO_DIR=$(@D)/nano-shared

# The one shared header, from the nano tarball linux/build.sh writes (the same
# git archive thimsy-nano builds from), so nothing untracked reaches the image.
THIMSY_STAGE_NANO_HEADERS = NanoRetroArchCmd.h
define THIMSY_STAGE_NANO_HEADERS_UNPACK
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/nano-shared --strip-components=1 \
		$(addprefix nano-$(THIMSY_GIT_SHA)/,$(THIMSY_STAGE_NANO_HEADERS))
endef
THIMSY_STAGE_POST_RSYNC_HOOKS += THIMSY_STAGE_NANO_HEADERS_UNPACK

# The feature marker Nano's Linux capabilities read (nano/platform/linux/
# Capabilities.h: /usr/share/thimsy/features/<name>); later packages
# (STAGE-2's quick-resume) add their own beside it.
define THIMSY_STAGE_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/stage
endef
THIMSY_STAGE_POST_INSTALL_TARGET_HOOKS += THIMSY_STAGE_INSTALL_MARKER

$(eval $(cmake-package))
