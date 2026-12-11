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

$(eval $(generic-package))
