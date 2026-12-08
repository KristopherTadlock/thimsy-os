################################################################################
#
# libthimsy-audioroute
#
################################################################################

# The routing PCM (AUDIO-ROUTE; linux/src/libthimsy-audioroute/README.md):
# alsa-lib's plugin libasound_module_pcm_thimsy_route.so, installed into
# /usr/lib/alsa-lib, where alsa-lib looks for "type thimsy_route".
#
# Its source is in this external tree (linux/src/libthimsy-audioroute/, MIT),
# which a public release publishes with the rest of linux/ at the tag, so a
# local site is enough here (IMPLEMENTATION.md E.3): legal-info saves no source
# for it. The version is the commit (build.sh passes THIMSY_GIT_SHA), so every
# commit gets its own build directory and the sources are synced again:
# Buildroot rsyncs a local site only once per build directory
# (build-integration-3).
#
# The armhf copy for 32-bit games (/usr/lib32/alsa-lib, a guessed path) is not
# built here yet: thimsy-session gives an armhf game THIMSY_AUDIO_ROUTE=launch
# while it is missing (TODO.md, AUDIO-ROUTE).
LIBTHIMSY_AUDIOROUTE_VERSION = $(or $(THIMSY_GIT_SHA),dev)
LIBTHIMSY_AUDIOROUTE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/libthimsy-audioroute
LIBTHIMSY_AUDIOROUTE_SITE_METHOD = local
LIBTHIMSY_AUDIOROUTE_LICENSE = MIT
LIBTHIMSY_AUDIOROUTE_LICENSE_FILES = LICENSE
LIBTHIMSY_AUDIOROUTE_DEPENDENCIES = alsa-lib host-pkgconf
LIBTHIMSY_AUDIOROUTE_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF

$(eval $(cmake-package))
