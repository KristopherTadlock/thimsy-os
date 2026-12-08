################################################################################
#
# thimsy-update
#
################################################################################

# thimsy-update (linux/docs/update.md; DECISIONS.md CU-UPDATER): System Update
# from an update file. The session's Update module starts
# /usr/libexec/thimsy/thimsy-update; /usr/bin/thimsy-update links to it for a
# person at a shell.
#
# Its source is in this external tree (linux/src/thimsy-update/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory (build-integration-3).
THIMSY_UPDATE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_UPDATE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-update
THIMSY_UPDATE_SITE_METHOD = local
THIMSY_UPDATE_LICENSE = MIT
THIMSY_UPDATE_LICENSE_FILES = LICENSE
THIMSY_UPDATE_DEPENDENCIES = libthimsy
THIMSY_UPDATE_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

# The feature marker Nano's Linux capability rule reads (Cap::OtaUpdate,
# marker "ota-update"; docs/linux/IMPLEMENTATION.md, "Catch-up registries"),
# and the shell link.
define THIMSY_UPDATE_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/ota-update
	ln -sf ../libexec/thimsy/thimsy-update $(TARGET_DIR)/usr/bin/thimsy-update
endef
THIMSY_UPDATE_POST_INSTALL_TARGET_HOOKS += THIMSY_UPDATE_INSTALL_MARKER

$(eval $(cmake-package))
