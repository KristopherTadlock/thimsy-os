################################################################################
#
# thimsy-btagent
#
################################################################################

# thimsy-btagent (linux/docs/bluetooth.md): the Bluetooth pairing agent, which
# D35bluetooth starts after bluetoothd. Selected by configs/fragments/
# bluetooth.fragment, the Bluetooth pack's fragment (OA-15): it needs
# libdbus, which only the pack has, so post-build.d/40-bt-pack.sh
# (tools/bt_pack.py, PACKAGES) moves it into bluetooth.erofs with BlueZ.
#
# Its source is in this external tree (linux/src/thimsy-btagent/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory and the sources are synced again: Buildroot
# rsyncs a local site only once per build directory (build-integration-3).
THIMSY_BTAGENT_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_BTAGENT_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-btagent
THIMSY_BTAGENT_SITE_METHOD = local
THIMSY_BTAGENT_LICENSE = MIT
THIMSY_BTAGENT_LICENSE_FILES = LICENSE
THIMSY_BTAGENT_DEPENDENCIES = libthimsy dbus host-pkgconf
THIMSY_BTAGENT_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

$(eval $(cmake-package))
