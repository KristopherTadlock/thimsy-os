################################################################################
#
# thimsy-padd
#
################################################################################

# thimsy-padd (IMPLEMENTATION.md F.2): one virtual gamepad, "Thimsy Gamepad",
# through uinput (decision I13). S01padd starts /usr/bin/thimsy-padd (G3a).
#
# Its source is in this external tree (linux/src/thimsy-padd/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory and the sources are synced again: Buildroot
# rsyncs a local site only once per build directory (build-integration-3).
THIMSY_PADD_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_PADD_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-padd
THIMSY_PADD_SITE_METHOD = local
# The binary compiles Nano's shared rule headers (below), which are Apache-2.0
# as the rest of nano/ is, so legal-info saves nano/LICENSE beside padd's own.
THIMSY_PADD_LICENSE = MIT, Apache-2.0 (the shared Nano rule headers)
THIMSY_PADD_LICENSE_FILES = LICENSE nano-shared/LICENSE
THIMSY_PADD_DEPENDENCIES = libthimsy
THIMSY_PADD_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF -DTHIMSY_NANO_DIR=$(@D)/nano-shared

# The hotkey layer compiles Nano's shared rule headers (OA-73: the same rules
# as Android's), header only. They come from the nano tarball linux/build.sh
# writes (the same git archive thimsy-nano builds from), so nothing untracked
# reaches the image. nano/LICENSE comes with them, for legal-info.
# NanoPadTransform.h and NanoPadRemap.h (the pad settings, PADD-XFORM), NanoTriggerGate.h, NanoKeepRule.h and
# NanoChordAxes.h are dual-licensed Apache-2.0 OR MIT (decision I5).
THIMSY_PADD_NANO_HEADERS = NanoHotkeyCombo.h NanoDpadAxis.h NanoBrowserPad.h NanoDeviceKeysRules.h NanoPadStandard.h \
	NanoButtonMap.h NanoPadMerge.h NanoRumbleRoute.h NanoPadLights.h NanoPadTransform.h NanoPadRemap.h NanoBackHold.h \
	NanoTwoFingerTap.h NanoPadActions.h NanoDockWake.h NanoLowMem.h NanoSlots.h \
	NanoTriggerGate.h NanoKeepRule.h NanoChordAxes.h
define THIMSY_PADD_NANO_HEADERS_UNPACK
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/nano-shared --strip-components=1 \
		$(addprefix nano-$(THIMSY_GIT_SHA)/,$(THIMSY_PADD_NANO_HEADERS) LICENSE)
endef
THIMSY_PADD_POST_RSYNC_HOOKS += THIMSY_PADD_NANO_HEADERS_UNPACK

# How many players each emulator gets (OA-85): Android's own table
# (mods/gammapad/players.txt, which linux/build.sh packs from HEAD as
# gammapad-<sha>.tar.gz) and the rows of the programs only Linux has.
THIMSY_PADD_PLAYERS_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/gammapad-$(THIMSY_GIT_SHA).tar.gz
define THIMSY_PADD_INSTALL_PLAYERS
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-padd: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the players table's tarball"; exit 1; }
	rm -rf $(@D)/thimsy-players
	mkdir -p $(@D)/thimsy-players
	$(TAR) -xzf $(THIMSY_PADD_PLAYERS_TARBALL) -C $(@D)/thimsy-players --strip-components=1
	cat $(@D)/thimsy-players/players.txt $(THIMSY_PADD_PKGDIR)/players-linux.txt \
		> $(@D)/thimsy-players/image.txt
	$(INSTALL) -D -m 0644 $(@D)/thimsy-players/image.txt $(TARGET_DIR)/usr/share/thimsy/padd/players.txt
endef
THIMSY_PADD_POST_INSTALL_TARGET_HOOKS += THIMSY_PADD_INSTALL_PLAYERS

# The feature marker Nano's Linux capabilities read (nano/platform/linux/
# Capabilities.h: /usr/share/thimsy/features/<name>): Cap::PadActions shows
# Gamepad Settings > Button Mapping > Custom Button Actions, which padd carries
# out (PADD-ACTIONS; docs/linux/DECISIONS.md CU-W40-D5-1); Cap::MouseMode, the
# Control Center's Mouse tile, which padd's pointer answers (PADD-MOUSE;
# CU-PADD-MOUSE-1).
define THIMSY_PADD_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/pad-actions
	touch $(TARGET_DIR)/usr/share/thimsy/features/mouse-mode
endef
THIMSY_PADD_POST_INSTALL_TARGET_HOOKS += THIMSY_PADD_INSTALL_MARKER

$(eval $(cmake-package))
