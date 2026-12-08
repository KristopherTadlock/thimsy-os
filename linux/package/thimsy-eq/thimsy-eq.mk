################################################################################
#
# thimsy-eq
#
################################################################################

# GammaEQ, the speaker EQ, as an alsa-lib plugin (FEATURE-GAPS S-15;
# docs/linux/DECISIONS.md CU-EQ; linux/src/thimsy-eq/README.md):
# libasound_module_pcm_thimsyeq.so in /usr/lib/alsa-lib, where alsa-lib looks
# for "type thimsyeq" (/etc/alsa/conf.d/30-eq.conf in the common overlay).
#
# Its source is in this external tree (linux/src/thimsy-eq/), which a public
# release publishes with the rest of linux/ at the tag, so a local site is
# enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it. The
# version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit gets
# its own build directory and the sources are synced again: Buildroot rsyncs a
# local site only once per build directory (build-integration-3).
THIMSY_EQ_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_EQ_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-eq
THIMSY_EQ_SITE_METHOD = local
# Apache-2.0 as Nano, whose GammaEqDsp.h it compiles (its LICENSE is Nano's);
# it links libthimsy (MIT) and alsa-lib (LGPL-2.1). A program of its own, so
# the MIT daemons take no Apache code (I5).
THIMSY_EQ_LICENSE = Apache-2.0
THIMSY_EQ_LICENSE_FILES = LICENSE
THIMSY_EQ_DEPENDENCIES = alsa-lib libthimsy host-pkgconf
THIMSY_EQ_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF -DTHIMSY_NANO_DIR=$(@D)/nano-shared

# The DSP header, from the nano tarball linux/build.sh writes (the same git
# archive thimsy-nano builds from), so nothing untracked reaches the image.
THIMSY_EQ_NANO_HEADERS = GammaEqDsp.h
define THIMSY_EQ_NANO_HEADERS_UNPACK
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/nano-shared --strip-components=1 \
		$(addprefix nano-$(THIMSY_GIT_SHA)/,$(THIMSY_EQ_NANO_HEADERS))
endef
THIMSY_EQ_POST_RSYNC_HOOKS += THIMSY_EQ_NANO_HEADERS_UNPACK

# The feature marker Nano's Linux capabilities read (nano/platform/linux/
# Capabilities.h: /usr/share/thimsy/features/<name>): Cap::SpeakerEq shows
# Settings > EQ's rows (nano/platform/linux/settings.d/eq.inc).
define THIMSY_EQ_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/speaker-eq
endef
THIMSY_EQ_POST_INSTALL_TARGET_HOOKS += THIMSY_EQ_INSTALL_MARKER

$(eval $(cmake-package))
