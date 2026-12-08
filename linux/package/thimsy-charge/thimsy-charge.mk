################################################################################
#
# thimsy-charge
#
################################################################################

# thimsy-charge (linux/src/thimsy-charge/README.md; FEATURE-GAPS Y-10;
# docs/linux/DECISIONS.md CU-CHARGE-SCREEN): the charge screen thimsy-session's
# Charge module runs instead of Nano on a boot a charger started. Selected by
# configs/fragments/features/charge.fragment, in every tier.
#
# Its source is in this external tree (linux/src/thimsy-charge/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory and the sources are synced again: Buildroot
# rsyncs a local site only once per build directory (build-integration-3).
THIMSY_CHARGE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_CHARGE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-charge
THIMSY_CHARGE_SITE_METHOD = local
THIMSY_CHARGE_LICENSE = MIT
THIMSY_CHARGE_LICENSE_FILES = LICENSE
THIMSY_CHARGE_DEPENDENCIES = libthimsy libdrm host-pkgconf
THIMSY_CHARGE_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

$(eval $(cmake-package))
