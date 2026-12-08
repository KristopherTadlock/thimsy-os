################################################################################
#
# thimsy-sharefs
#
################################################################################

# WebDAV and FTP network shares (FEATURE-GAPS N-1/webdav-ftp; docs/linux/DECISIONS.md
# CU-WEBDAV; linux/src/thimsy-sharefs/README.md): /usr/libexec/thimsy/thimsy-sharefs, a FUSE
# client on libcurl that thimsy-session's Shares module starts as nano for each
# switched-on WebDAV or FTP share (OA-83, OQ-WEBDAV: a port of Android's
# gammaos-sharefs curl back end).
#
# Its source is in this external tree (linux/src/thimsy-sharefs/), which a public
# release publishes with the rest of linux/ at the tag, so a local site is enough
# here (IMPLEMENTATION.md E.3): legal-info saves no source for it. The version is
# the commit (build.sh passes THIMSY_GIT_SHA), so every commit gets its own build
# directory (build-integration-3).
THIMSY_SHAREFS_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_SHAREFS_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-sharefs
THIMSY_SHAREFS_SITE_METHOD = local
# Apache-2.0, as GammaOS's gammaos-sharefs; it links libcurl (curl licence) and
# libfuse3 (LGPL-2.1, dynamically). A program of its own, so the MIT daemons take
# no Apache code (I5).
THIMSY_SHAREFS_LICENSE = Apache-2.0
THIMSY_SHAREFS_LICENSE_FILES = LICENSE
THIMSY_SHAREFS_DEPENDENCIES = libcurl libfuse3 host-pkgconf
THIMSY_SHAREFS_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

# The feature marker Nano's Linux capabilities read (nano/platform/linux/
# Capabilities.cpp: /usr/share/thimsy/features/<name>): Cap::NetworkSharesFuse
# offers WebDAV and FTP in the share type chooser (NanoMenuShares.cpp). The
# Network Shares row itself needs the family's network-shares marker as well.
define THIMSY_SHAREFS_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/network-shares-fuse
endef
THIMSY_SHAREFS_POST_INSTALL_TARGET_HOOKS += THIMSY_SHAREFS_INSTALL_MARKER

# Buildroot's libfuse3 installs fusermount3 setuid root (LIBFUSE3_PERMISSIONS).
# Nothing here needs it: the session mounts as root and hands the client an opened
# /dev/fuse. This line comes after libfuse3's in the permissions table (external
# packages are read after Buildroot's own), so makedevs leaves it 0755, and no
# setuid program is added to the image. TODO(WEBDAV, Phase 0): check the built
# image with "find / -perm -4000" (linux/docs/session.md, "Network shares").
define THIMSY_SHAREFS_PERMISSIONS
	/usr/bin/fusermount3 f 0755 0 0 - - - - -
endef

$(eval $(cmake-package))
