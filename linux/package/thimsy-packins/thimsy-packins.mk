################################################################################
#
# thimsy-packins
#
################################################################################

# The pack-in games (FEATURE-GAPS E-25, CU-W40-D9b-1): linux/build.sh runs
# scripts/bundled_roms.py at HEAD on mods/bundled-roms.txt and
# mods/pack-in-media.txt, with no GammaOS pack, ROMs/ and ES-DE/ at the top and
# Nano's index naming @GAMES@, and packs the result as pack-ins-<sha>.tar.gz
# with its hash file. Installed in /usr/share/thimsy/pack-ins/: ROMs/, ES-DE/
# and nano-index.json, which D60firstboot copies onto the games drive the first
# boot makes, putting the drive's folder in place of @GAMES@.
THIMSY_PACKINS_VERSION = $(THIMSY_GIT_SHA)
THIMSY_PACKINS_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_PACKINS_SITE_METHOD = file
THIMSY_PACKINS_SOURCE = pack-ins-$(THIMSY_PACKINS_VERSION).tar.gz
# Each game's own license, beside it in ROMs/. legal-info saves the source
# tarball, which holds them all, and bundled-roms.txt, which names each game's
# license (its license= fields); build.sh puts it at the tarball's top.
THIMSY_PACKINS_LICENSE = Freely redistributable, per game (see the license file of each game)
THIMSY_PACKINS_LICENSE_FILES = bundled-roms.txt
THIMSY_PACKINS_REDISTRIBUTE = YES

define THIMSY_PACKINS_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-packins: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_PACKINS_PRE_DOWNLOAD_HOOKS += THIMSY_PACKINS_CHECK_SOURCE

define THIMSY_PACKINS_INSTALL_TARGET_CMDS
	rm -rf $(TARGET_DIR)/usr/share/thimsy/pack-ins
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/pack-ins
	cp -a $(@D)/ROMs $(TARGET_DIR)/usr/share/thimsy/pack-ins/
	if [ -d $(@D)/ES-DE ]; then cp -a $(@D)/ES-DE $(TARGET_DIR)/usr/share/thimsy/pack-ins/; fi
	$(INSTALL) -m 0644 $(@D)/data/system/nano_scrape/index.json \
		$(TARGET_DIR)/usr/share/thimsy/pack-ins/nano-index.json
endef

$(eval $(generic-package))
