################################################################################
#
# thimsy-hotkeys
#
################################################################################

# The universal hotkey profiles (CU-W40-D2-1): mods/hotkeys/ at HEAD, which
# linux/build.sh packs as hotkeys-<sha>.tar.gz with its hash file. Only the
# profiles with a Linux file (mods/hotkeys/linux/<id>.json) are installed, each
# the shared profile with Linux's actions, definitions and settings rules
# (tools/hotkey_profiles.py); the rest are Android emulators' profiles.
THIMSY_HOTKEYS_VERSION = $(THIMSY_GIT_SHA)
THIMSY_HOTKEYS_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_HOTKEYS_SITE_METHOD = file
THIMSY_HOTKEYS_SOURCE = hotkeys-$(THIMSY_HOTKEYS_VERSION).tar.gz
THIMSY_HOTKEYS_LICENSE = Apache-2.0
THIMSY_HOTKEYS_LICENSE_FILES = linux/README.md
THIMSY_HOTKEYS_DEPENDENCIES = host-python3

define THIMSY_HOTKEYS_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-hotkeys: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_HOTKEYS_PRE_DOWNLOAD_HOOKS += THIMSY_HOTKEYS_CHECK_SOURCE

define THIMSY_HOTKEYS_INSTALL_TARGET_CMDS
	rm -rf $(TARGET_DIR)/usr/share/thimsy/hotkeys
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/hotkey_profiles.py \
		--base $(@D) --linux $(@D)/linux --out $(TARGET_DIR)/usr/share/thimsy/hotkeys
endef

# The games with more than two players and their adapters in RetroArch's cores
# (OA-86): Android's table, where Nano looks for it (nano/NanoRaConfig.h's
# kMultitapTable, through the image's /system/etc link).
THIMSY_HOTKEYS_MULTITAP_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/retroarch-multitap-$(THIMSY_GIT_SHA).tar.gz
define THIMSY_HOTKEYS_INSTALL_MULTITAP
	rm -rf $(@D)/thimsy-multitap
	mkdir -p $(@D)/thimsy-multitap
	$(TAR) -xzf $(THIMSY_HOTKEYS_MULTITAP_TARBALL) -C $(@D)/thimsy-multitap --strip-components=1
	$(INSTALL) -D -m 0644 $(@D)/thimsy-multitap/games.json \
		$(TARGET_DIR)/usr/share/thimsy/system/etc/gammapad/retroarch-multitap.json
endef
THIMSY_HOTKEYS_POST_INSTALL_TARGET_HOOKS += THIMSY_HOTKEYS_INSTALL_MULTITAP

$(eval $(generic-package))
